#include "pch.h"
#include "AudioVisualizerController.h"
#include "MainWindow.xaml.h"
#include "ViewportInteractionHelper.h"

#include <winrt/Microsoft.UI.Xaml.Automation.h>

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Media::Imaging;

namespace winrt::FractalStudio::implementation
{
    namespace
    {
        constexpr int kSidebarSpectrumW = 256;
        constexpr int kSidebarSpectrumH = 44;
        constexpr int kViewportSpectrumW = 288;
        constexpr int kViewportSpectrumH = 48;

        hstring FormatPercent(float v)
        {
            return to_hstring(static_cast<int>(std::lround(std::clamp(v, 0.0f, 1.0f) * 100.0f))) + L"%";
        }
    }

    AudioVisualizerController::AudioVisualizerController(MainWindow& window) noexcept
        : m_window(window)
    {
    }

    void AudioVisualizerController::Initialize()
    {
        ScopedEventSuppress suppress(m_window.SuppressEventDepth());

        m_sidebarSpectrumBitmap = WriteableBitmap(kSidebarSpectrumW, kSidebarSpectrumH);
        if (auto img = m_window.SidebarSpectrumImage())
        {
            img.Source(m_sidebarSpectrumBitmap);
        }

        m_viewportSpectrumBitmap = WriteableBitmap(kViewportSpectrumW, kViewportSpectrumH);
        if (auto img = m_window.ViewportSpectrumImage())
        {
            img.Source(m_viewportSpectrumBitmap);
        }

        if (auto presetCombo = m_window.AudioPresetComboBox())
        {
            presetCombo.Items().Clear();
            for (const auto preset : Fractal::GetAllAudioReactivityPresets())
            {
                presetCombo.Items().Append(box_value(Fractal::GetAudioPresetName(preset)));
            }
        }

        RefreshDevices();
        SyncControlsFromSettings();
        ClearMeters();
        UpdateOverlayButtonVisual();
        UpdateViewportSpectrumVisibility();
        m_window.SyncInspectorStatusIndicators();
    }

    void AudioVisualizerController::Shutdown()
    {
        m_pausedForExport = false;
        StopCapture(false);
    }

    void AudioVisualizerController::PauseForExport()
    {
        if (m_active)
        {
            m_pausedForExport = true;
            StopCapture(false);
        }
    }

    void AudioVisualizerController::ResumeAfterExport()
    {
        if (!m_pausedForExport || m_window.IsClosed()) return;
        m_pausedForExport = false;
        if (!StartCaptureForSelectedSource())
        {
            StopCapture(true, m_capture.LastError().c_str());
        }
    }

    void AudioVisualizerController::RefreshDevices(std::wstring const& preserveId)
    {
        auto combo = m_window.AudioSourceComboBox();
        if (!combo) return;

        std::wstring selectedId = preserveId;
        if (selectedId.empty())
        {
            const int prevIdx = combo.SelectedIndex();
            if (prevIdx >= 0 && static_cast<size_t>(prevIdx) < m_devices.size())
            {
                selectedId = m_devices[static_cast<size_t>(prevIdx)].id;
            }
        }

        m_devices = Fractal::EnumerateAudioSources();

        ScopedEventSuppress suppress(m_window.SuppressEventDepth());
        combo.Items().Clear();
        int matchIdx = 0;
        for (size_t i = 0; i < m_devices.size(); ++i)
        {
            combo.Items().Append(box_value(m_devices[i].displayName));
            if (!selectedId.empty() && m_devices[i].id == selectedId)
            {
                matchIdx = static_cast<int>(i);
            }
        }
        if (!m_devices.empty())
        {
            combo.SelectedIndex(matchIdx);
        }
    }

    void AudioVisualizerController::SyncControlsFromSettings()
    {
        ScopedEventSuppress suppress(m_window.SuppressEventDepth());

        if (auto combo = m_window.AudioPresetComboBox())
        {
            combo.SelectedIndex(static_cast<int>(m_settings.preset));
        }
        if (auto sl = m_window.AudioSensitivitySlider())
        {
            sl.Value(m_settings.sensitivity);
        }
        if (auto txt = m_window.AudioSensitivityValueText())
        {
            txt.Text(FormatFloat(m_settings.sensitivity, 2) + L"x");
        }
        if (auto sl = m_window.AudioSmoothingSlider())
        {
            sl.Value(m_settings.smoothing);
        }
        if (auto txt = m_window.AudioSmoothingValueText())
        {
            txt.Text(FormatPercent(m_settings.smoothing));
        }
        if (auto tg = m_window.ViewportSpectrumToggle())
        {
            tg.IsOn(m_settings.showViewportSpectrum);
        }

        auto setTarget = [](Slider const& sl, TextBlock const& txt, float v)
        {
            if (sl) sl.Value(v);
            if (txt) txt.Text(FormatPercent(v));
        };
        setTarget(m_window.AudioPhaseSlider(), m_window.AudioPhaseValueText(), m_settings.phaseAmount);
        setTarget(m_window.AudioFrequencySlider(), m_window.AudioFrequencyValueText(), m_settings.frequencyAmount);
        setTarget(m_window.AudioLightStrengthSlider(), m_window.AudioLightStrengthValueText(), m_settings.lightingStrengthAmount);
        setTarget(m_window.AudioLightAzimuthSlider(), m_window.AudioLightAzimuthValueText(), m_settings.lightingAzimuthAmount);
        setTarget(m_window.AudioZoomSurgeSlider(), m_window.AudioZoomSurgeValueText(), m_settings.zoomSurgeAmount);
        setTarget(m_window.AudioJuliaSlider(), m_window.AudioJuliaValueText(), m_settings.juliaAmount);
    }

    void AudioVisualizerController::SetStatusText(std::wstring const& message)
    {
        if (m_window.IsClosed()) return;
        if (auto txt = m_window.AudioStatusText())
        {
            txt.Text(message);
            txt.Visibility(message.empty() ? Visibility::Collapsed : Visibility::Visible);
        }
    }

    void AudioVisualizerController::UpdateOverlayButtonVisual()
    {
        if (m_window.IsClosed()) return;
        if (auto icon = m_window.OverlayAudioToggleIcon())
        {
            icon.Glyph(m_active ? L"\uE767" : L"\uE8D6");
            if (auto brush = m_window.ResolveThemeBrush(
                    m_active ? L"PlayActionForegroundBrush" : L"OverlayButtonForegroundBrush"))
            {
                icon.Foreground(brush);
            }
        }
        if (auto btn = m_window.OverlayAudioToggleButton())
        {
            const wchar_t* tip = m_active
                ? L"Stop Audio-Reactive Visualizer (Ctrl+Shift+A)"
                : L"Start Audio-Reactive Visualizer (Ctrl+Shift+A)";
            ToolTipService::SetToolTip(btn, box_value(tip));
            Automation::AutomationProperties::SetName(btn, tip);
        }
    }

    void AudioVisualizerController::SyncThemeVisuals()
    {
        UpdateOverlayButtonVisual();
        if (!m_active)
        {
            ClearMeters();
        }
    }

    void AudioVisualizerController::UpdateViewportSpectrumVisibility()
    {
        if (m_window.IsClosed()) return;
        if (auto overlay = m_window.ViewportSpectrumOverlay())
        {
            const bool show = m_active && m_settings.showViewportSpectrum;
            overlay.Visibility(show ? Visibility::Visible : Visibility::Collapsed);
        }
    }

    void AudioVisualizerController::RefreshSidebarMeter()
    {
        if (m_window.IsClosed() || !m_window.IsAudioTabVisible()) return;
        const Fractal::AudioFrameMetrics metrics = m_active ? m_lastMetrics : Fractal::AudioFrameMetrics{};
        RenderSidebarSpectrum(metrics);
        UpdateSidebarBandsReadout(metrics);
    }

    void AudioVisualizerController::ClearMeters()
    {
        m_lastMetrics = {};
        RenderMeters(m_lastMetrics);
        if (auto bands = m_window.AudioBandsReadoutText())
        {
            bands.Text(L"Bass 0%  |  Mid 0%  |  Treble 0%");
        }
    }

    void AudioVisualizerController::RenderSidebarSpectrum(const Fractal::AudioFrameMetrics& metrics)
    {
        if (m_window.IsClosed() || !m_sidebarSpectrumBitmap || !m_window.IsAudioTabVisible()) return;
        const auto liveReq = m_window.Palette().GetLiveColorRequest();
        const Fractal::ColorTheme& theme = liveReq->palette.theme;
        const float phase = liveReq->palette.phaseOffset;
        const bool invert = liveReq->palette.invert;
        const bool dark = m_window.IsEffectiveDarkTheme();

        WriteWriteableBitmapPixels(m_sidebarSpectrumBitmap, [&](uint32_t* pixels, size_t count)
        {
            if (count == static_cast<size_t>(kSidebarSpectrumW) * kSidebarSpectrumH)
            {
                Fractal::RenderSpectrumBarsBgra(
                    metrics, theme, phase, invert, pixels, kSidebarSpectrumW, kSidebarSpectrumH, dark);
            }
        });
    }

    void AudioVisualizerController::UpdateSidebarBandsReadout(const Fractal::AudioFrameMetrics& metrics)
    {
        if (m_window.IsClosed() || !m_window.IsAudioTabVisible()) return;
        auto bands = m_window.AudioBandsReadoutText();
        if (!bands) return;
        if (!m_active)
        {
            bands.Text(L"Bass 0%  |  Mid 0%  |  Treble 0%");
            return;
        }
        std::wostringstream ss;
        ss << L"Bass " << static_cast<int>(std::lround(metrics.bass * 100.0f)) << L"%  |  "
           << L"Mid " << static_cast<int>(std::lround(metrics.mid * 100.0f)) << L"%  |  "
           << L"Treble " << static_cast<int>(std::lround(metrics.treble * 100.0f)) << L"%";
        if (metrics.beat > 0.35f)
        {
            ss << L"  \u2022 BEAT";
        }
        bands.Text(ss.str());
    }

    void AudioVisualizerController::RenderMeters(const Fractal::AudioFrameMetrics& metrics)
    {
        if (m_window.IsClosed()) return;
        RenderSidebarSpectrum(metrics);

        if (m_viewportSpectrumBitmap && m_active && m_settings.showViewportSpectrum)
        {
            const auto liveReq = m_window.Palette().GetLiveColorRequest();
            const Fractal::ColorTheme& theme = liveReq->palette.theme;
            const float phase = liveReq->palette.phaseOffset;
            const bool invert = liveReq->palette.invert;
            const bool dark = m_window.IsEffectiveDarkTheme();

            WriteWriteableBitmapPixels(m_viewportSpectrumBitmap, [&](uint32_t* pixels, size_t count)
            {
                if (count == static_cast<size_t>(kViewportSpectrumW) * kViewportSpectrumH)
                {
                    Fractal::RenderSpectrumBarsBgra(
                        metrics, theme, phase, invert, pixels, kViewportSpectrumW, kViewportSpectrumH, dark);
                }
            });
        }
    }

    bool AudioVisualizerController::StartCaptureForSelectedSource()
    {
        if (m_window.IsClosed() || m_window.Export().IsBlockingExportActive()) return false;

        std::wstring devId;
        bool isLoopback = true;
        if (auto combo = m_window.AudioSourceComboBox())
        {
            const int idx = combo.SelectedIndex();
            if (idx >= 0 && static_cast<size_t>(idx) < m_devices.size())
            {
                devId = m_devices[static_cast<size_t>(idx)].id;
                isLoopback = m_devices[static_cast<size_t>(idx)].isLoopback;
            }
        }

        m_analyzer.Reset();
        m_evaluator.Reset();
        m_currentMod = {};

        if (!m_capture.Start(devId, isLoopback))
        {
            return false;
        }

        m_active = true;
        m_lastTickTime = std::chrono::steady_clock::now();
        m_lastUiTextTime = m_lastTickTime;
        m_lastDeviceLabel = m_capture.ActiveDeviceLabel();
        SetStatusText(L"Listening: " + m_lastDeviceLabel);

        if (auto panel = m_window.AudioSettingsPanel())
        {
            panel.Visibility(Visibility::Visible);
        }
        UpdateOverlayButtonVisual();
        UpdateViewportSpectrumVisibility();
        m_window.SyncInspectorStatusIndicators();

        auto weak = m_window.GetWeak();
        m_renderingRevoker = Media::CompositionTarget::Rendering(
            winrt::auto_revoke,
            [weak](auto&&, auto&&)
            {
                if (auto self = weak.get(); self && !self->IsClosed())
                {
                    self->Audio().OnRendering();
                }
            });
        return true;
    }

    void AudioVisualizerController::StopCapture(bool clearUiToggle, wchar_t const* statusMessage)
    {
        m_renderingRevoker.revoke();
        m_capture.Stop();
        const bool wasActive = m_active;
        m_active = false;
        m_currentMod = {};
        m_analyzer.Reset();
        m_evaluator.Reset();

        if (!m_window.IsClosed())
        {
            if (wasActive)
            {
                m_window.Palette().ClearAudioModulation();
                m_window.Julia().ClearAudioJuliaModulation();
            }
            if (clearUiToggle)
            {
                ScopedEventSuppress suppress(m_window.SuppressEventDepth());
                if (auto toggle = m_window.AudioReactiveToggle())
                {
                    toggle.IsOn(false);
                }
            }
            if (statusMessage && statusMessage[0] != L'\0')
            {
                SetStatusText(statusMessage);
            }
            else
            {
                SetStatusText({});
            }
            ClearMeters();
            UpdateOverlayButtonVisual();
            UpdateViewportSpectrumVisibility();
            m_window.SyncInspectorStatusIndicators();
        }
    }

    void AudioVisualizerController::Toggle()
    {
        if (m_window.IsClosed() || m_window.Export().IsBlockingExportActive()) return;
        if (auto toggle = m_window.AudioReactiveToggle())
        {
            toggle.IsOn(!m_active);
        }
        else if (m_active)
        {
            StopCapture(true);
        }
        else if (!StartCaptureForSelectedSource())
        {
            StopCapture(true, m_capture.LastError().c_str());
        }
    }

    void AudioVisualizerController::OnToggleChanged()
    {
        if (m_window.IsSuppressingEvents() || !m_window.AudioReactiveToggle()) return;
        const bool wantOn = m_window.AudioReactiveToggle().IsOn();
        if (wantOn)
        {
            if (!StartCaptureForSelectedSource())
            {
                const std::wstring err = m_capture.LastError();
                StopCapture(true, err.empty() ? L"Could not start audio capture." : err.c_str());
            }
        }
        else
        {
            StopCapture(false);
        }
    }

    void AudioVisualizerController::OnSourceSelectionChanged()
    {
        if (m_window.IsSuppressingEvents() || !m_active) return;
        if (!StartCaptureForSelectedSource())
        {
            const std::wstring err = m_capture.LastError();
            StopCapture(true, err.empty() ? L"Could not open selected audio source." : err.c_str());
        }
    }

    void AudioVisualizerController::OnRefreshSourcesClick()
    {
        if (m_window.IsClosed()) return;
        RefreshDevices();
    }

    void AudioVisualizerController::OnPresetSelectionChanged()
    {
        if (m_window.IsSuppressingEvents() || !m_window.AudioPresetComboBox()) return;
        const int idx = m_window.AudioPresetComboBox().SelectedIndex();
        const auto presets = Fractal::GetAllAudioReactivityPresets();
        if (idx < 0 || static_cast<size_t>(idx) >= presets.size()) return;
        const auto chosen = presets[static_cast<size_t>(idx)];
        if (chosen == Fractal::AudioReactivityPreset::Custom)
        {
            m_settings.preset = Fractal::AudioReactivityPreset::Custom;
            return;
        }
        m_settings.ApplyPreset(chosen);
        SyncControlsFromSettings();
    }

    void AudioVisualizerController::OnSensitivitySliderChanged(double newValue)
    {
        if (m_window.IsSuppressingEvents()) return;
        m_settings.sensitivity = static_cast<float>(std::clamp(
            newValue,
            static_cast<double>(Fractal::AudioReactivitySettings::MinSensitivity),
            static_cast<double>(Fractal::AudioReactivitySettings::MaxSensitivity)));
        if (auto txt = m_window.AudioSensitivityValueText())
        {
            txt.Text(FormatFloat(m_settings.sensitivity, 2) + L"x");
        }
    }

    void AudioVisualizerController::OnSmoothingSliderChanged(double newValue)
    {
        if (m_window.IsSuppressingEvents()) return;
        m_settings.smoothing = static_cast<float>(std::clamp(
            newValue,
            static_cast<double>(Fractal::AudioReactivitySettings::MinSmoothing),
            static_cast<double>(Fractal::AudioReactivitySettings::MaxSmoothing)));
        if (auto txt = m_window.AudioSmoothingValueText())
        {
            txt.Text(FormatPercent(m_settings.smoothing));
        }
        if (m_settings.preset != Fractal::AudioReactivityPreset::Custom)
        {
            m_settings.preset = Fractal::AudioReactivityPreset::Custom;
            ScopedEventSuppress suppress(m_window.SuppressEventDepth());
            if (auto combo = m_window.AudioPresetComboBox())
            {
                combo.SelectedIndex(static_cast<int>(Fractal::AudioReactivityPreset::Custom));
            }
        }
    }

    void AudioVisualizerController::OnTargetSliderChanged()
    {
        if (m_window.IsSuppressingEvents()) return;
        auto readSlider = [](Slider const& sl, TextBlock const& txt, float& field)
        {
            if (!sl) return;
            field = static_cast<float>(std::clamp(sl.Value(), 0.0, 1.0));
            if (txt) txt.Text(FormatPercent(field));
        };
        readSlider(m_window.AudioPhaseSlider(), m_window.AudioPhaseValueText(), m_settings.phaseAmount);
        readSlider(m_window.AudioFrequencySlider(), m_window.AudioFrequencyValueText(), m_settings.frequencyAmount);
        readSlider(m_window.AudioLightStrengthSlider(), m_window.AudioLightStrengthValueText(), m_settings.lightingStrengthAmount);
        readSlider(m_window.AudioLightAzimuthSlider(), m_window.AudioLightAzimuthValueText(), m_settings.lightingAzimuthAmount);
        readSlider(m_window.AudioZoomSurgeSlider(), m_window.AudioZoomSurgeValueText(), m_settings.zoomSurgeAmount);
        readSlider(m_window.AudioJuliaSlider(), m_window.AudioJuliaValueText(), m_settings.juliaAmount);

        if (m_settings.preset != Fractal::AudioReactivityPreset::Custom)
        {
            m_settings.preset = Fractal::AudioReactivityPreset::Custom;
            ScopedEventSuppress suppress(m_window.SuppressEventDepth());
            if (auto combo = m_window.AudioPresetComboBox())
            {
                combo.SelectedIndex(static_cast<int>(Fractal::AudioReactivityPreset::Custom));
            }
        }
    }

    void AudioVisualizerController::OnViewportSpectrumToggled()
    {
        if (m_window.IsSuppressingEvents() || !m_window.ViewportSpectrumToggle()) return;
        m_settings.showViewportSpectrum = m_window.ViewportSpectrumToggle().IsOn();
        UpdateViewportSpectrumVisibility();
    }

    void AudioVisualizerController::OnRendering()
    {
        if (!m_active || m_window.IsClosed())
        {
            m_renderingRevoker.revoke();
            return;
        }

        const auto now = std::chrono::steady_clock::now();
        const double dt = std::chrono::duration<double>(now - m_lastTickTime).count();
        if (dt < 0.015) return; // Cap around ~60 FPS on high-refresh displays
        m_lastTickTime = now;

        if (!m_capture.IsRunning())
        {
            const std::wstring err = m_capture.LastError();
            StopCapture(true, err.empty() ? L"Audio capture stopped." : err.c_str());
            return;
        }

        const std::wstring curDev = m_capture.ActiveDeviceLabel();
        if (!curDev.empty() && curDev != m_lastDeviceLabel)
        {
            m_lastDeviceLabel = curDev;
            SetStatusText(L"Listening: " + curDev);
        }

        uint32_t sampleRate = 48000u;
        const size_t n = m_capture.DrainSamples(m_drainScratch, sampleRate);
        if (n > 0)
        {
            m_analyzer.PushSamples(m_drainScratch.data(), n, sampleRate);
        }

        const Fractal::AudioFrameMetrics metrics = m_analyzer.Analyze(dt, m_settings.smoothing);
        m_lastMetrics = metrics;
        m_currentMod = m_evaluator.Step(metrics, m_settings, dt);

        // Apply non-destructive palette & 3D lighting overlay
        m_window.Palette().SetAudioModulation(m_currentMod);

        // Apply Julia c perturbation or tour speed boost when Julia companion is visible
        if (m_window.Julia().IsVisible())
        {
            m_window.Julia().ApplyAudioJuliaModulation(
                m_currentMod.juliaOffsetX,
                m_currentMod.juliaOffsetY,
                m_currentMod.juliaTourSpeedMultiplier,
                m_settings.juliaAmount > 1e-4f);
        }

        // Update palette-matched spectrum meters
        RenderMeters(metrics);

        // Throttle text readouts to ~12 Hz to keep XAML layout completely stutter-free
        if (now - m_lastUiTextTime >= std::chrono::milliseconds(80))
        {
            m_lastUiTextTime = now;
            UpdateSidebarBandsReadout(metrics);
        }
    }
}
