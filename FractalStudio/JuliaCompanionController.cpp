#include "pch.h"
#include "JuliaCompanionController.h"
#include "MainWindow.xaml.h"
#include "FramePresentation.h"
#include "JuliaView.h"
#include "ViewState.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <sstream>

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Media::Imaging;
using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::Foundation::Numerics;

namespace winrt::FractalStudio::implementation
{
    JuliaCompanionController::JuliaCompanionController(MainWindow& window) noexcept
        : m_window(window)
    {
    }

    void JuliaCompanionController::Shutdown()
    {
        StopTravel(false);
        if (m_travelTimer)
        {
            m_travelTimer.Stop();
        }
        m_drag.Reset();
        if (m_renderer)
        {
            m_renderer->Stop();
        }
    }

    void JuliaCompanionController::CancelRender()
    {
        if (m_renderer)
        {
            m_renderer->Cancel();
        }
    }

    void JuliaCompanionController::RecolorIfVisible()
    {
        if (!m_visible) return;
        m_window.Palette().RecolorBitmap(m_bitmap, m_displayedConfig, m_iterations, m_samples);
    }

    void JuliaCompanionController::RestoreState(
        bool visible,
        Fractal::FractalType type,
        const Fractal::BigFloat& juliaX,
        const Fractal::BigFloat& juliaY,
        const Fractal::BigFloat& centerX,
        const Fractal::BigFloat& centerY,
        double zoom)
    {
        if (m_window.IsClosed()) return;
        StopTravel(false);
        m_audioAnchorActive = false;
        m_travelWaiting = false;
        m_drag.Reset();
        if (m_window.JuliaSurface()) m_window.JuliaSurface().ReleasePointerCaptures();

        const bool effectiveVisible = visible && Fractal::SupportsJuliaCompanion(type);
        m_visible = effectiveVisible;
        {
            ScopedEventSuppress suppress(m_window.SuppressEventDepth());
            if (m_window.ShowJuliaToggle()) m_window.ShowJuliaToggle().IsOn(effectiveVisible);
        }
        m_window.JuliaPane().Visibility(effectiveVisible ? Visibility::Visible : Visibility::Collapsed);
        m_window.JuliaSettingsPanel().Visibility(effectiveVisible ? Visibility::Visible : Visibility::Collapsed);
        UpdateLayout();

        if (!effectiveVisible)
        {
            if (m_renderer) m_renderer->Cancel();
            m_hasFrame = false;
            m_preserveViewOnFirstSize = false;
            m_window.JuliaPointMarker().Visibility(Visibility::Collapsed);
            return;
        }

        if (!m_renderer)
        {
            m_renderer = m_window.CreateBackgroundRenderer([](MainWindow& w)
            {
                w.Julia().OnRenderCompleted();
            });
        }

        m_initialized = true;
        m_config.fractalType = type;
        m_config.juliaSet = true;
        m_config.juliaX = juliaX;
        m_config.juliaY = juliaY;
        m_config.SetCenter(centerX, centerY);
        m_config.zoom = std::isfinite(zoom)
            ? std::clamp(zoom, Fractal::MinZoom, Fractal::MaxZoom)
            : 1.0;
        m_config.renderStride = 1;
        m_config.edgeRefine = true;
        m_preserveViewOnFirstSize = !m_sized;

        UpdateParameterReadout(m_config);
        UpdateMarker();
        if (!UpdateViewportMetrics(m_window.RasterizationScale()))
        {
            Render();
        }
    }

    Fractal::FractalConfig JuliaCompanionController::SnapshotBaseConfig(bool fromDisplayed) const noexcept
    {
        Fractal::FractalConfig out = fromDisplayed ? m_displayedConfig : m_config;
        if (m_audioAnchorActive)
        {
            out.juliaX = m_audioBaseJuliaX;
            out.juliaY = m_audioBaseJuliaY;
        }
        return out;
    }

    void JuliaCompanionController::OnViewToggled()
    {
        if (m_window.IsSuppressingEvents() || m_window.IsClosed()) return;
        const auto mainType = m_window.Config().fractalType;
        m_visible = m_window.ShowJuliaToggle().IsOn() && Fractal::SupportsJuliaCompanion(mainType);
        m_window.JuliaPane().Visibility(m_visible ? Visibility::Visible : Visibility::Collapsed);
        m_window.JuliaSettingsPanel().Visibility(m_visible ? Visibility::Visible : Visibility::Collapsed);
        UpdateLayout();
        m_drag.Reset();
        m_window.JuliaSurface().ReleasePointerCaptures();
        if (!m_visible)
        {
            StopTravel(false);
            if (m_audioAnchorActive)
            {
                m_config.juliaX = m_audioBaseJuliaX;
                m_config.juliaY = m_audioBaseJuliaY;
                m_audioAnchorActive = false;
            }
            m_travelWaiting = false;
            m_config.renderStride = 1;
            if (m_renderer) m_renderer->Cancel();
            m_hasFrame = false;
            m_preserveViewOnFirstSize = false;
            m_window.JuliaPointMarker().Visibility(Visibility::Collapsed);
            m_window.RecordNavigationPoint(Fractal::NavigationCommitKind::Discrete);
            return;
        }
        if (!m_renderer)
        {
            m_renderer = m_window.CreateBackgroundRenderer([](MainWindow& w)
            {
                w.Julia().OnRenderCompleted();
            });
        }
        if (!m_initialized || m_config.fractalType != mainType)
        {
            OnUseCenterClick();
        }
        else
        {
            if (!UpdateViewportMetrics(m_window.RasterizationScale()))
            {
                Render();
            }
            m_window.RecordNavigationPoint(Fractal::NavigationCommitKind::Discrete);
        }
        UpdateMarker();
    }

    void JuliaCompanionController::OnCloseClick()
    {
        m_window.ShowJuliaToggle().IsOn(false);
    }

    void JuliaCompanionController::OnViewportLayoutSizeChanged()
    {
        if (m_traveling) UpdateLayout();
    }

    void JuliaCompanionController::UpdateLayout()
    {
        if (m_window.IsClosed()) return;
        const bool burningShip = m_window.Config().fractalType == Fractal::FractalType::BurningShip;
        m_window.JuliaHudTitleText().Text(burningShip ? L"BURNING SHIP JULIA" : L"JULIA SET");
        m_window.ReferenceViewportText().Text(burningShip ? L"BURNING SHIP REFERENCE" : L"MANDELBROT REFERENCE");
        m_window.JuliaInstructionsText().Text(burningShip
            ? L"Click a point in Burning Ship to choose c. Drag either image to pan; scroll to zoom."
            : L"Click a point in Mandelbrot to choose c. Drag either image to pan; scroll to zoom.");
        m_window.JuliaUseCenterButton().Content(
            box_value(burningShip ? L"Use Burning Ship Center" : L"Use Mandelbrot Center"));

        const bool touring = m_visible && m_traveling;
        const bool split = m_visible && !touring;
        m_window.JuliaColumn().Width(GridLength{ split ? 1.0 : 0.0, split ? GridUnitType::Star : GridUnitType::Pixel });
        Controls::Grid::SetColumn(m_window.JuliaPane(), touring ? 0 : 1);
        m_window.JuliaPane().BorderThickness(Thickness{ touring ? 0.0 : 1.0, 0.0, 0.0, 0.0 });

        auto pane = m_window.MainViewportPane();
        pane.HorizontalAlignment(touring ? HorizontalAlignment::Left : HorizontalAlignment::Stretch);
        pane.VerticalAlignment(touring ? VerticalAlignment::Bottom : VerticalAlignment::Stretch);
        pane.Margin(touring ? Thickness{ 16.0, 16.0, 16.0, 16.0 } : Thickness{});
        pane.BorderThickness(touring ? Thickness{ 1.0, 1.0, 1.0, 1.0 } : Thickness{});
        pane.CornerRadius(touring ? CornerRadius{ 8.0, 8.0, 8.0, 8.0 } : CornerRadius{});
        double pipWidth = 0.0;
        double pipHeight = 0.0;
        if (touring)
        {
            // A bounded 4:3 overview stays small as the main Julia view grows,
            // and shrinks with narrow/short windows instead of covering the view.
            pipWidth = std::max(0.0, std::min({ 360.0,
                (m_window.ViewportLayout().ActualWidth() - 32.0) * 0.34,
                (m_window.ViewportLayout().ActualHeight() - 32.0) * 0.5 }));
            pipHeight = pipWidth * 0.75;
            pane.Width(pipWidth);
            pane.Height(pipHeight);
            if (!pane.Shadow()) pane.Shadow(Media::ThemeShadow());
        }
        else
        {
            pane.Width(std::numeric_limits<double>::quiet_NaN());
            pane.Height(std::numeric_limits<double>::quiet_NaN());
            pane.Shadow(nullptr);
        }
        pane.Translation(float3{ 0.0f, 0.0f, touring ? 24.0f : 0.0f });
        m_window.MainViewportOverlays().Visibility(touring ? Visibility::Collapsed : Visibility::Visible);
        m_window.ReferenceViewportLabel().Visibility(touring ? Visibility::Visible : Visibility::Collapsed);
        m_window.JuliaWindowControls().Visibility(touring ? Visibility::Visible : Visibility::Collapsed);
        m_window.JuliaHud().Margin(Thickness{ 12.0, 12.0, touring ? 112.0 : 12.0, 12.0 });
        m_window.ShowJuliaToggle().OnContent(box_value(touring ? L"Tour with picture in picture" : L"Side-by-side view"));

        // Keep ViewportSpectrumOverlay unobstructed when the Julia Tour PiP occupies the bottom-left corner.
        if (auto spectrumOverlay = m_window.ViewportSpectrumOverlay())
        {
            if (touring && pipWidth > 0.0)
            {
                const double layoutW = m_window.ViewportLayout().ActualWidth();
                const double besideLeft = 16.0 + pipWidth + 12.0;
                if (layoutW - (besideLeft + 306.0) >= 240.0)
                {
                    spectrumOverlay.Margin(Thickness{ besideLeft, 16.0, 16.0, 16.0 });
                }
                else
                {
                    spectrumOverlay.Margin(Thickness{ 16.0, 16.0, 16.0, 16.0 + pipHeight + 12.0 });
                }
            }
            else
            {
                spectrumOverlay.Margin(Thickness{ 16.0, 16.0, 16.0, 16.0 });
            }
        }
        m_window.SyncInspectorStatusIndicators();
    }

    void JuliaCompanionController::OnUseCenterClick()
    {
        const auto view = m_window.PresentationCamera();
        SelectParameter(view.hpCenterX, view.hpCenterY);
    }

    void JuliaCompanionController::SelectParameter(const Fractal::BigFloat& x, const Fractal::BigFloat& y, bool recordHistory)
    {
        StopTravel(false);
        m_audioAnchorActive = false;
        m_initialized = true;
        m_preserveViewOnFirstSize = false;
        m_config.fractalType = m_window.Config().fractalType;
        m_config.juliaX = x;
        m_config.juliaY = y;
        Fractal::ResetJuliaView(m_config);
        UpdateParameterReadout(m_config);
        UpdateMarker();
        if (recordHistory)
        {
            m_window.RecordNavigationPoint(Fractal::NavigationCommitKind::Discrete);
        }
        Render();
    }

    void JuliaCompanionController::UpdateParameterReadout(const Fractal::FractalConfig& config)
    {
        m_window.JuliaParameterText().Text(
            L"c = " + hstring(config.juliaX.ToWString(12)) + L" " + hstring(config.juliaY.ToWString(12)) + L"i");
    }

    void JuliaCompanionController::UpdateTravelControls()
    {
        if (m_window.IsClosed()) return;
        m_window.JuliaTravelButton().IsChecked(m_traveling);
        m_window.JuliaTravelButton().Content(box_value(m_traveling ? L"Stop Random Tour" : L"Start Random Tour"));
        m_window.UpdatePlayStopVisual(
            m_window.JuliaTravelIcon(),
            m_window.JuliaTravelOverlayButton(),
            m_traveling,
            L"Start Random Julia Tour",
            L"Stop Random Julia Tour",
            L"Start random Julia tour",
            L"Stop random Julia tour");
        m_window.SyncInspectorStatusIndicators();
    }

    void JuliaCompanionController::OnTravelClick()
    {
        if (m_traveling) StopTravel();
        else StartTravel();
    }

    void JuliaCompanionController::OnTravelSpeedChanged(double newValue)
    {
        if (m_window.IsSuppressingEvents()) return;
        m_travelSpeed = std::clamp(newValue, 0.2, 2.0);
        if (m_window.JuliaTravelSpeedText())
        {
            std::wostringstream text;
            text << std::fixed << std::setprecision(1) << m_travelSpeed << L"x";
            m_window.JuliaTravelSpeedText().Text(text.str());
        }
    }

    void JuliaCompanionController::StartTravel()
    {
        if (!m_visible || !m_sized || m_window.IsClosed() ||
            m_window.Export().IsBlockingExportActive() || m_window.Export().IsExportDialogOpen() ||
            !m_renderer)
        {
            UpdateTravelControls();
            return;
        }
        m_audioAnchorActive = false;
        if (m_window.Zoom().IsAnimating()) m_window.Zoom().Stop(false);
        m_window.ResetMainDrag();
        m_drag.Reset();
        m_window.JuliaSurface().ReleasePointerCaptures();

        auto& mainCfg = m_window.Config();
        // Keep the full route visible without changing the user's iteration baseline or palette.
        const auto& bookmarks = Fractal::GetBookmarks(mainCfg.fractalType);
        if (!bookmarks.empty())
        {
            mainCfg.SetCenter(bookmarks[0].centerX, bookmarks[0].centerY);
            mainCfg.zoom = bookmarks[0].zoom;
        }
        else
        {
            mainCfg.SetCenter(-0.75, 0.0);
            mainCfg.zoom = 1.0;
        }
        mainCfg.renderStride = 1;
        mainCfg.edgeRefine = true;
        if (m_window.AutoScaleIterations())
        {
            mainCfg.maxIterations = Fractal::FractalEngine::RecommendMaxIterations(
                mainCfg.zoom, mainCfg.fractalType, m_window.BaseIterations());
        }
        {
            ScopedEventSuppress suppress(m_window.SuppressEventDepth());
            m_window.BookmarksComboBox().SelectedIndex(0);
            m_window.SyncMaxIterationsUi(mainCfg.maxIterations);
        }
        m_window.Zoom().SyncTargetInputsFromCenter();
        m_window.RenderFractal();

        const bool hasMatchingJuliaFrame = m_hasFrame && m_displayedConfig.fractalType == mainCfg.fractalType;
        const auto& selected = hasMatchingJuliaFrame ? m_displayedConfig : m_config;
        const auto seed = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
        const auto point = m_tour.Start(selected.juliaX.ToDouble(), selected.juliaY.ToDouble(), seed, mainCfg.fractalType);
        m_config.fractalType = mainCfg.fractalType;
        m_config.juliaX = Fractal::BigFloat(point.real());
        m_config.juliaY = Fractal::BigFloat(point.imag());
        Fractal::ResetJuliaView(m_config);
        m_config.renderStride = 2;
        m_traveling = true;
        UpdateLayout();
        UpdateTravelControls();
        if (!m_travelTimer)
        {
            m_travelTimer = DispatcherTimer();
            m_travelTimer.Interval(std::chrono::milliseconds(16));
            auto weak = m_window.GetWeak();
            m_travelTimer.Tick([weak](auto&&, auto&&)
            {
                if (auto window = weak.get(); window && !window->IsClosed())
                {
                    window->Julia().AdvanceTravel();
                }
            });
        }
        m_travelLastAdvance = std::chrono::steady_clock::now();
        Render();
        m_travelTimer.Start();
    }

    void JuliaCompanionController::StopTravel(bool renderFinalFrame)
    {
        if (!m_traveling) return;
        m_traveling = false;
        m_travelWaiting = false;
        if (m_travelTimer) m_travelTimer.Stop();
        if (m_renderer) m_renderer->Cancel();
        if (m_hasFrame && m_displayedConfig.fractalType == m_config.fractalType)
        {
            m_config.juliaX = m_displayedConfig.juliaX;
            m_config.juliaY = m_displayedConfig.juliaY;
        }
        m_config.renderStride = 1;
        UpdateLayout();
        UpdateTravelControls();
        if (!m_window.IsClosed())
        {
            UpdateParameterReadout(m_config);
            UpdateMarker();
            if (renderFinalFrame)
            {
                m_window.RecordNavigationPoint(Fractal::NavigationCommitKind::Discrete);
            }
        }
        if (renderFinalFrame) Render();
    }

    void JuliaCompanionController::AdvanceTravel()
    {
        // One frame at a time: never cancel useful animation work or queue camera jumps
        // behind a slow renderer. Expensive views advance more slowly, with bounded c steps.
        if (!m_traveling || !m_visible || m_window.IsClosed() || m_travelWaiting ||
            m_drag.isDragging || !m_hasFrame) return;
        const auto now = std::chrono::steady_clock::now();
        const double elapsed = std::chrono::duration<double>(now - m_travelLastAdvance).count();
        m_travelLastAdvance = now;
        const auto point = m_tour.Advance(std::min(elapsed, 1.0 / 30.0) * m_travelSpeed * m_audioTourSpeedMultiplier);
        m_config.juliaX = Fractal::BigFloat(point.real());
        m_config.juliaY = Fractal::BigFloat(point.imag());
        m_config.renderStride = 2;
        Render(true);
    }

    void JuliaCompanionController::ApplyAudioJuliaModulation(
        double offsetX,
        double offsetY,
        double tourSpeedMult,
        bool enablePerturb)
    {
        m_audioTourSpeedMultiplier = std::clamp(tourSpeedMult, 0.5, 3.0);
        if (!enablePerturb)
        {
            ClearAudioJuliaModulation();
            return;
        }
        if (!m_visible || !m_sized || m_traveling || m_drag.isDragging ||
            m_window.IsClosed() || m_window.Export().IsBlockingExportActive())
        {
            return;
        }

        if (!m_audioAnchorActive)
        {
            m_audioBaseJuliaX = m_config.juliaX;
            m_audioBaseJuliaY = m_config.juliaY;
            m_audioAnchorActive = true;
            m_lastAudioJuliaSubmit = std::chrono::steady_clock::time_point{};
        }

        const auto now = std::chrono::steady_clock::now();
        if (m_travelWaiting || (now - m_lastAudioJuliaSubmit) < std::chrono::milliseconds(60))
        {
            return;
        }
        m_lastAudioJuliaSubmit = now;
        m_config.juliaX = m_audioBaseJuliaX + Fractal::BigFloat(offsetX);
        m_config.juliaY = m_audioBaseJuliaY + Fractal::BigFloat(offsetY);
        m_config.renderStride = 2;
        UpdateParameterReadout(m_config);
        UpdateMarker();
        Render(true);
    }

    void JuliaCompanionController::ClearAudioJuliaModulation()
    {
        m_audioTourSpeedMultiplier = 1.0;
        if (!m_audioAnchorActive) return;
        m_audioAnchorActive = false;
        if (m_traveling || m_window.IsClosed()) return;
        m_config.juliaX = m_audioBaseJuliaX;
        m_config.juliaY = m_audioBaseJuliaY;
        m_config.renderStride = 1;
        if (m_visible)
        {
            UpdateParameterReadout(m_config);
            UpdateMarker();
            Render();
        }
    }

    void JuliaCompanionController::UpdateMarker()
    {
        if (!m_visible || !m_window.HasPresentation()) return;
        const auto mainType = m_window.Config().fractalType;
        const bool useDisplayed = m_traveling && m_hasFrame && m_displayedConfig.fractalType == mainType;
        const auto& shown = useDisplayed ? m_displayedConfig : m_config;
        const auto [px, py] = Fractal::ProjectPoint(m_window.PresentationCamera(), shown.juliaX, shown.juliaY);
        const double scale = m_window.RasterizationScale();
        const double dipX = Fractal::PhysicalToDip(px, scale);
        const double dipY = Fractal::PhysicalToDip(py, scale);
        if (!std::isfinite(dipX) || !std::isfinite(dipY) || std::abs(dipX) > 1e6 || std::abs(dipY) > 1e6)
        {
            m_window.JuliaPointMarker().Visibility(Visibility::Collapsed);
            return;
        }
        m_window.JuliaPointMarker().Translation(float3{ static_cast<float>(dipX - 7.0), static_cast<float>(dipY - 7.0), 0.0f });
        m_window.JuliaPointMarker().Visibility(Visibility::Visible);
    }

    void JuliaCompanionController::OnViewportSizeChanged(double dipWidth, double dipHeight)
    {
        if (!m_visible || dipWidth <= 0.0 || dipHeight <= 0.0) return;
        m_dipWidth = dipWidth;
        m_dipHeight = dipHeight;
        ApplyViewportClip(m_window.JuliaSurface(), static_cast<float>(dipWidth), static_cast<float>(dipHeight));
        UpdateViewportMetrics(m_window.RasterizationScale());
    }

    bool JuliaCompanionController::UpdateViewportMetrics(double rasterScale)
    {
        if (!m_visible || m_dipWidth <= 0.0 || m_dipHeight <= 0.0) return false;
        const int width = Fractal::DipToPhysicalPixels(m_dipWidth, rasterScale, 64);
        const int height = Fractal::DipToPhysicalPixels(m_dipHeight, rasterScale, 64);
        m_window.JuliaImage().Width(Fractal::PhysicalToDip(width, rasterScale));
        m_window.JuliaImage().Height(Fractal::PhysicalToDip(height, rasterScale));
        if (m_sized && m_config.width == width && m_config.height == height) return false;

        m_config.width = width;
        m_config.height = height;
        if ((!m_sized && !m_preserveViewOnFirstSize) || m_traveling)
        {
            Fractal::ResetJuliaView(m_config);
            if (m_traveling) m_config.renderStride = 2;
        }
        m_preserveViewOnFirstSize = false;
        m_sized = true;
        Render();
        return true;
    }

    void JuliaCompanionController::RefreshSettings()
    {
        if (!m_visible) return;
        const auto& mainCfg = m_window.Config();
        const int iterations = m_window.AutoScaleIterations()
            ? Fractal::FractalEngine::RecommendMaxIterations(
                m_config.zoom, m_config.fractalType, m_window.BaseIterations())
            : mainCfg.maxIterations;
        if (m_config.maxIterations != iterations ||
            m_config.smooth != mainCfg.smooth ||
            m_config.coloringMode != mainCfg.coloringMode ||
            m_config.interiorColoringMode != mainCfg.interiorColoringMode)
        {
            Render();
        }
    }

    void JuliaCompanionController::Render(bool continueTravel)
    {
        if (!m_visible || m_window.IsClosed() || m_window.Export().IsBlockingExportActive() || !m_renderer || !m_sized)
            return;
        const auto& mainCfg = m_window.Config();
        m_config.maxIterations = m_window.AutoScaleIterations()
            ? Fractal::FractalEngine::RecommendMaxIterations(
                m_config.zoom, m_config.fractalType, m_window.BaseIterations())
            : mainCfg.maxIterations;
        m_config.smooth = mainCfg.smooth;
        m_config.coloringMode = mainCfg.coloringMode;
        m_config.interiorColoringMode = mainCfg.interiorColoringMode;
        if (!continueTravel)
        {
            m_hasFrame = false;
            m_travelWaiting = false;
            m_window.JuliaTimingText().Text(L"Rendering...");
        }
        else
        {
            m_travelWaiting = true;
        }
        m_renderer->Submit(m_config, !continueTravel);
    }

    void JuliaCompanionController::OnRenderCompleted()
    {
        if (!m_visible || m_window.IsClosed() || !m_renderer) return;
        auto result = m_renderer->TakeCompleted(m_iterations, {}, &m_samples);
        if (!result) return;
        if (result->error)
        {
            StopTravel(false);
            m_renderer->Cancel();
            m_window.JuliaTimingText().Text(L"Rendering failed. Try another point or fewer iterations.");
            return;
        }
        m_displayedConfig = result->config;
        if (!m_bitmap || m_bitmap.PixelWidth() != result->config.width || m_bitmap.PixelHeight() != result->config.height)
        {
            m_bitmap = WriteableBitmap(result->config.width, result->config.height);
            m_window.JuliaImage().Source(m_bitmap);
        }
        m_window.Palette().RecolorBitmap(m_bitmap, m_displayedConfig, m_iterations, m_samples);
        m_hasFrame = true;
        m_travelWaiting = false;
        UpdateParameterReadout(result->config);
        UpdateMarker();

        std::wostringstream zoom, timing;
        zoom << L"Zoom: " << std::setprecision(3) << result->config.zoom << L"x";
        zoom << L"\nCenter: (" << result->config.hpCenterX.ToWString(10) << L", " << result->config.hpCenterY.ToWString(10) << L")";
        timing << std::fixed << std::setprecision(1) << L"Fractal: " << result->elapsedMs << L" ms | Iter: " << result->config.maxIterations;
        m_window.JuliaZoomText().Text(zoom.str());
        m_window.JuliaTimingText().Text(timing.str());
    }

    void JuliaCompanionController::ApplyZoom(
        double factor,
        double pivotPx,
        double pivotPy,
        Fractal::NavigationCommitKind commitKind)
    {
        if (!m_visible) return;
        Fractal::FractalEngine::ZoomViewport(m_config, factor, pivotPx, pivotPy);
        m_config.renderStride = 1;
        m_window.RecordNavigationPoint(commitKind);
        Render();
    }

    void JuliaCompanionController::OnPointerPressed(Input::PointerRoutedEventArgs const& e)
    {
        BeginViewportDrag(m_drag, m_window.JuliaSurface(), e, m_config);
    }

    void JuliaCompanionController::OnPointerMoved(Input::PointerRoutedEventArgs const& e)
    {
        const auto move = UpdateViewportDrag(
            m_drag, m_window.JuliaSurface(), e, m_config, m_window.RasterizationScale(), 0.0);
        if (!move.moved) return;
        m_config.renderStride = 2;
        Render();
        e.Handled(true);
    }

    void JuliaCompanionController::OnPointerReleased(Input::PointerRoutedEventArgs const& e)
    {
        const auto release = EndViewportDrag(m_drag, m_window.JuliaSurface(), e);
        if (!release.wasDragging) return;
        if (release.hasMoved)
        {
            m_window.RecordNavigationPoint(Fractal::NavigationCommitKind::Discrete);
        }
        if (!m_traveling && m_config.renderStride != 1)
        {
            m_config.renderStride = 1;
            Render();
        }
    }

    void JuliaCompanionController::OnPointerWheelChanged(Input::PointerRoutedEventArgs const& e)
    {
        double factor = 1.0, pivotPx = 0.0, pivotPy = 0.0;
        if (ComputeWheelZoom(m_window.JuliaSurface(), e, m_window.RasterizationScale(), factor, pivotPx, pivotPy))
        {
            ApplyZoom(factor, pivotPx, pivotPy, Fractal::NavigationCommitKind::CoalescedZoom);
        }
    }

    void JuliaCompanionController::OnDoubleTapped(Input::DoubleTappedRoutedEventArgs const& e)
    {
        double pivotPx = 0.0, pivotPy = 0.0;
        ComputeDoubleTapZoom(m_window.JuliaSurface(), e, m_window.RasterizationScale(), pivotPx, pivotPy);
        ApplyZoom(2.0, pivotPx, pivotPy, Fractal::NavigationCommitKind::Discrete);
    }

    void JuliaCompanionController::OnZoomInClick()
    {
        const auto [px, py] = ViewportCenterPivot(m_config.width, m_config.height);
        ApplyZoom(1.25, px, py, Fractal::NavigationCommitKind::CoalescedZoom);
    }

    void JuliaCompanionController::OnZoomOutClick()
    {
        const auto [px, py] = ViewportCenterPivot(m_config.width, m_config.height);
        ApplyZoom(0.8, px, py, Fractal::NavigationCommitKind::CoalescedZoom);
    }

    void JuliaCompanionController::OnResetClick()
    {
        Fractal::ResetJuliaView(m_config);
        m_window.RecordNavigationPoint(Fractal::NavigationCommitKind::Discrete);
        Render();
    }

    void JuliaCompanionController::OnCopyCoordsClick()
    {
        if (!m_hasFrame) return;
        Fractal::ViewState state{};
        state.config = SnapshotBaseConfig(true);
        state.palette = m_window.Palette().SnapshotSettings();
        m_window.CopyTextToClipboard(
            Fractal::SerializeViewState(state),
            m_window.JuliaTimingText(),
            L"Julia coordinates and parameter copied.");
    }
}
