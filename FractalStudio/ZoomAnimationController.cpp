#include "pch.h"
#include "ZoomAnimationController.h"
#include "MainWindow.xaml.h"
#include "ViewportInteractionHelper.h"
#include "ViewState.h"

#include <algorithm>
#include <cmath>

using namespace winrt;
using namespace Microsoft::UI::Xaml;

namespace winrt::FractalStudio::implementation
{
    ZoomAnimationController::ZoomAnimationController(MainWindow& window) noexcept
        : m_window(window)
    {
    }

    void ZoomAnimationController::Shutdown()
    {
        m_renderingRevoker.revoke();
        m_stagedFrame.hasFrame = false;
        m_isZoomAnimating = false;
    }

    bool ZoomAnimationController::TryStageCompletedFrame(Fractal::BackgroundRenderer& renderer)
    {
        // Immediately drain completed work so the worker starts the next frame without
        // waiting for VSync, then swap bitmap + transform atomically inside OnRendering.
        auto result = renderer.TakeCompleted(
            m_stagedFrame.iterations,
            {},
            &m_stagedFrame.samples,
            &m_stagedFrame.pixels);
        if (!result) return false;
        if (result->error)
        {
            m_stagedFrame.hasFrame = false;
            Stop(false);
            renderer.Cancel();
            m_window.HudTimingText().Text(L"Fractal rendering failed. Try another view or a lower iteration count.");
            return true;
        }
        m_zoomPacer.RecordFrameTurnaround(result->elapsedMs + result->colorElapsedMs + 2.0);
        m_stagedFrame.result = std::move(*result);
        m_stagedFrame.hasFrame = true;
        return true;
    }

    void ZoomAnimationController::SyncTargetInputsFromCenter()
    {
        const auto& cfg = m_window.Config();
        m_zoomTargetX = cfg.hpCenterX;
        m_zoomTargetY = cfg.hpCenterY;
        m_hasActiveRandomTarget = false;
        UpdateTargetTextBoxes();
    }

    void ZoomAnimationController::SyncManualTargetVisibility()
    {
        if (auto panel = m_window.ManualTargetPanel())
        {
            const bool showManual = Fractal::ShouldShowManualZoomTarget(
                m_autoPickInterestingTarget, m_zoomInDirection);
            panel.Visibility(showManual ? Visibility::Visible : Visibility::Collapsed);
        }
    }

    void ZoomAnimationController::UpdateTargetTextBoxes()
    {
        if (!m_window.TargetXTextBox() || !m_window.TargetYTextBox()) return;

        const size_t decimals = Fractal::CoordinateDecimalPlaces(m_window.Config().zoom);
        ScopedEventSuppress suppress(m_window.SuppressEventDepth());
        m_targetXText = winrt::hstring(m_zoomTargetX.ToWString(decimals));
        m_targetYText = winrt::hstring(m_zoomTargetY.ToWString(decimals));
        m_window.TargetXTextBox().Text(m_targetXText);
        m_window.TargetYTextBox().Text(m_targetYText);
    }

    void ZoomAnimationController::PickAndApplyRandomTarget()
    {
        if (!m_window.HasCurrentFrame() || m_window.Iterations().empty())
        {
            const auto& cfg = m_window.Config();
            m_zoomTargetX = cfg.hpCenterX;
            m_zoomTargetY = cfg.hpCenterY;
            m_hasActiveRandomTarget = false;
            return;
        }

        m_hasActiveRandomTarget = Fractal::FractalEngine::PickInterestingTarget(
            m_window.DisplayedConfig(), m_window.Iterations(), m_zoomTargetX, m_zoomTargetY);
        m_retargetPanProgress = 0.0;
        m_framesSinceRetarget = 0;
        if (m_isZoomAnimating && m_zoomInDirection)
        {
            if (auto* renderer = m_window.MainRenderer())
            {
                renderer->SetReferenceAnchor(m_zoomTargetX, m_zoomTargetY);
            }
        }
        UpdateTargetTextBoxes();
    }

    void ZoomAnimationController::SetZoomDirection(bool zoomIn)
    {
        m_zoomInDirection = zoomIn;
        if (m_isZoomAnimating)
        {
            if (auto* renderer = m_window.MainRenderer())
            {
                if (zoomIn) renderer->SetReferenceAnchor(m_zoomTargetX, m_zoomTargetY);
                else renderer->ClearReferenceAnchor();
            }
        }
        if (!m_window.ZoomDirectionInToggle() || !m_window.ZoomDirectionOutToggle()) return;

        ScopedEventSuppress suppress(m_window.SuppressEventDepth());
        m_window.ZoomDirectionInToggle().IsChecked(zoomIn);
        m_window.ZoomDirectionOutToggle().IsChecked(!zoomIn);
        SyncManualTargetVisibility();
        if (m_isZoomAnimating) m_window.SyncInspectorStatusIndicators();
    }

    void ZoomAnimationController::Start()
    {
        if (m_window.Export().IsBlockingExportActive() || m_window.Export().IsExportDialogOpen()) return;
        m_window.Julia().StopTravel(false);

        const auto& cfg = m_window.Config();
        if (m_autoPickInterestingTarget && m_zoomInDirection)
        {
            if (!m_window.HasCurrentFrame() || !m_hasActiveRandomTarget ||
                Fractal::FractalEngine::ShouldRetargetZoom(
                    m_window.DisplayedConfig(), m_window.Iterations(), m_zoomTargetX, m_zoomTargetY))
            {
                PickAndApplyRandomTarget();
            }
        }
        else if (m_window.TargetXTextBox() && m_window.TargetYTextBox())
        {
            // Preserve the exact target when the user has not edited its formatted text.
            Fractal::BigFloat parsedX = m_zoomTargetX;
            Fractal::BigFloat parsedY = m_zoomTargetY;
            const bool validX = m_window.TargetXTextBox().Text() == m_targetXText ||
                Fractal::BigFloat::TryParse(m_window.TargetXTextBox().Text(), parsedX);
            const bool validY = m_window.TargetYTextBox().Text() == m_targetYText ||
                Fractal::BigFloat::TryParse(m_window.TargetYTextBox().Text(), parsedY);

            m_zoomTargetX = validX ? parsedX : cfg.hpCenterX;
            m_zoomTargetY = validY ? parsedY : cfg.hpCenterY;
            m_retargetPanProgress = 1.0;

            if (!validX || !validY)
            {
                SyncTargetInputsFromCenter();
            }
        }
        else
        {
            m_zoomTargetX = cfg.hpCenterX;
            m_zoomTargetY = cfg.hpCenterY;
            m_retargetPanProgress = 1.0;
        }

        // If already at the zoom bound in the chosen direction, return.
        if ((m_zoomInDirection && cfg.zoom >= Fractal::FractalEngine::MaxZoom) ||
            (!m_zoomInDirection && cfg.zoom <= Fractal::FractalEngine::MinZoom))
        {
            return;
        }

        const double lastFractalMs = m_window.LastFractalTimeMs();
        const double seedRenderMs = (lastFractalMs > 0.0) ? (lastFractalMs + 2.0) : 16.0;
        m_zoomPacer.Reset(seedRenderMs, Fractal::PresentationZoomSpeed(m_zoomSpeed, seedRenderMs));
        m_stagedFrame.hasFrame = false;
        m_isZoomAnimating = true;
        m_lastZoomFrameTime = std::chrono::steady_clock::now();
        m_lastHudUpdateTime = m_lastZoomFrameTime;
        if (auto* renderer = m_window.MainRenderer())
        {
            if (m_zoomInDirection) renderer->SetReferenceAnchor(m_zoomTargetX, m_zoomTargetY);
            else renderer->ClearReferenceAnchor();
        }
        m_window.RenderFractal(true);

        if (m_window.StartZoomButton()) m_window.StartZoomButton().IsEnabled(false);
        if (m_window.StopZoomButton()) m_window.StopZoomButton().IsEnabled(true);
        m_window.UpdatePlayStopVisual(
            m_window.OverlayPlayZoomIcon(), m_window.OverlayPlayZoomButton(), true,
            L"Start Animated Zoom", L"Stop Animated Zoom");
        m_window.SyncInspectorStatusIndicators();

        auto weak = m_window.GetWeak();
        m_renderingRevoker = Media::CompositionTarget::Rendering(
            winrt::auto_revoke,
            [weak](auto&&, auto&&)
            {
                if (auto self = weak.get(); self && !self->IsClosed())
                {
                    self->Zoom().OnRendering();
                }
            });
    }

    void ZoomAnimationController::Stop(bool renderFinalFrame)
    {
        m_renderingRevoker.revoke();
        m_stagedFrame.hasFrame = false;
        const bool wasAnimating = m_isZoomAnimating;
        auto& cfg = m_window.Config();
        if (wasAnimating && m_window.HasPresentation())
        {
            const auto view = m_window.PresentationCamera();
            cfg.SetCenter(view.hpCenterX, view.hpCenterY);
            cfg.zoom = view.zoom;
        }
        m_isZoomAnimating = false;
        if (wasAnimating && !m_window.IsClosed())
        {
            m_window.RecordNavigationPoint(Fractal::NavigationCommitKind::Discrete);
        }
        if (auto* renderer = m_window.MainRenderer())
        {
            renderer->ClearReferenceAnchor();
        }
        cfg.renderStride = 1;
        cfg.edgeRefine = true;

        if (m_window.StartZoomButton()) m_window.StartZoomButton().IsEnabled(true);
        if (m_window.StopZoomButton()) m_window.StopZoomButton().IsEnabled(false);
        m_window.UpdatePlayStopVisual(
            m_window.OverlayPlayZoomIcon(), m_window.OverlayPlayZoomButton(), false,
            L"Start Animated Zoom", L"Stop Animated Zoom");
        m_window.SyncInspectorStatusIndicators();

        if (m_window.AutoScaleIterations())
        {
            const int recommended = Fractal::FractalEngine::RecommendMaxIterations(
                cfg.zoom, cfg.fractalType, m_window.BaseIterations());
            cfg.maxIterations = recommended;
            m_window.SyncMaxIterationsUi(recommended);
        }

        if (!m_autoPickInterestingTarget || !m_hasActiveRandomTarget)
        {
            SyncTargetInputsFromCenter();
        }
        else
        {
            UpdateTargetTextBoxes();
        }

        if (m_window.Palette().IsAnimationRunning())
        {
            m_window.Palette().SyncPhaseSliderFromOffset();
        }

        if (renderFinalFrame) m_window.RenderFractal();
        else m_window.UpdateHud(m_window.LastFractalTimeMs(), m_window.LastColorTimeMs());
    }

    void ZoomAnimationController::Toggle()
    {
        if (m_isZoomAnimating) Stop();
        else Start();
    }

    void ZoomAnimationController::OnRandomTargetToggleChanged()
    {
        if (m_window.IsSuppressingEvents() || !m_window.RandomTargetToggle()) return;
        m_autoPickInterestingTarget = m_window.RandomTargetToggle().IsOn();
        m_hasActiveRandomTarget = false;
        SyncManualTargetVisibility();

        if (m_autoPickInterestingTarget && m_isZoomAnimating && m_zoomInDirection)
        {
            PickAndApplyRandomTarget();
        }
    }

    void ZoomAnimationController::OnZoomSpeedChanged(double newSpeed)
    {
        if (m_window.IsSuppressingEvents()) return;
        m_zoomSpeed = newSpeed;
        if (m_window.ZoomSpeedValueText())
        {
            m_window.ZoomSpeedValueText().Text(FormatFloat(m_zoomSpeed, 1) + L"x");
        }
        if (m_isZoomAnimating)
        {
            m_window.SyncInspectorStatusIndicators();
        }
    }

    void ZoomAnimationController::OnRendering()
    {
        if (m_window.IsClosed() || !m_isZoomAnimating)
        {
            m_renderingRevoker.revoke();
            return;
        }

        const auto now = std::chrono::steady_clock::now();
        double dt = std::chrono::duration<double>(now - m_lastZoomFrameTime).count();
        m_lastZoomFrameTime = now;
        dt = std::clamp(dt, 0.001, 0.050);

        // A resize or manual jump needs its first valid frame before motion can resume.
        if (!m_window.HasCurrentFrame() || !m_window.HasPresentation())
        {
            return;
        }

        auto& cfg = m_window.Config();

        // 1. Atomically swap any staged completed frame into the bitmap right before
        //    updating the visual transform on this VSync commit.
        if (m_stagedFrame.hasFrame)
        {
            m_stagedFrame.hasFrame = false;
            if (Fractal::FrameCoversViewport(m_stagedFrame.result.config, cfg))
            {
                m_window.CommitStagedMainFrame(
                    m_stagedFrame.result,
                    m_stagedFrame.iterations,
                    m_stagedFrame.samples,
                    m_stagedFrame.pixels);

                // Retarget hysteresis counts completed frames, not display VSyncs.
                ++m_framesSinceRetarget;
                if (m_autoPickInterestingTarget && m_zoomInDirection &&
                    (!m_hasActiveRandomTarget ||
                     (m_framesSinceRetarget >= 15 &&
                      Fractal::FractalEngine::ShouldRetargetZoom(
                          m_window.DisplayedConfig(), m_window.Iterations(), m_zoomTargetX, m_zoomTargetY))))
                {
                    PickAndApplyRandomTarget();
                }
            }
        }

        // 2. Smoothly advance the camera with in-flight render awareness and soft edge braking.
        m_retargetPanProgress = std::min(1.0, m_retargetPanProgress + dt / 0.40);
        const double s = m_retargetPanProgress;
        const double panBlend = std::clamp(s * s * (3.0 - 2.0 * s), 0.08, 1.0);

        const double probeSpeed = std::max(0.05, m_zoomPacer.hasSpeed ? m_zoomPacer.currentSpeed : m_zoomSpeed);
        auto probeCamera = cfg;
        Fractal::FractalEngine::StepZoomAnimation(
            probeCamera,
            m_zoomTargetX,
            m_zoomTargetY,
            std::exp2((m_zoomInDirection ? 1.0 : -1.0) * probeSpeed * dt),
            panBlend);
        const double spanX = 3.0 / cfg.zoom;
        const double aspect = (cfg.width > 0 && cfg.height > 0)
            ? (static_cast<double>(cfg.height) / static_cast<double>(cfg.width))
            : 1.0;
        const double spanY = spanX * aspect;
        const bool jump = std::abs((probeCamera.hpCenterX - cfg.hpCenterX).ToDouble()) > spanX * 2.0 ||
            std::abs((probeCamera.hpCenterY - cfg.hpCenterY).ToDouble()) > spanY * 2.0;

        auto* renderer = m_window.MainRenderer();
        const double brake = jump ? 1.0 : Fractal::DirectionalFrameBrake(m_window.DisplayedConfig(), cfg, probeCamera);
        const double inFlightMs = renderer ? renderer->ActiveRenderElapsedMs() : 0.0;
        const double audioSpeedMult = m_window.Audio().CurrentZoomSpeedMultiplier();
        const double modulatedZoomSpeed = std::clamp(m_zoomSpeed * audioSpeedMult, 0.1, Fractal::MaxMovieZoomSpeed * 1.5);
        const double speed = m_zoomPacer.AdvanceSpeed(modulatedZoomSpeed, dt, inFlightMs, brake);
        const double exponent = (m_zoomInDirection ? 1.0 : -1.0) * speed * dt;
        const double factor = std::exp2(exponent);

        auto nextCamera = cfg;
        Fractal::FractalEngine::StepZoomAnimation(
            nextCamera, m_zoomTargetX, m_zoomTargetY, factor, panBlend);
        cfg = jump ? nextCamera : Fractal::LimitCameraToFrame(m_window.DisplayedConfig(), cfg, nextCamera);

        const bool canContinue = m_zoomInDirection
            ? cfg.zoom < Fractal::FractalEngine::MaxZoom
            : cfg.zoom > Fractal::FractalEngine::MinZoom;

        if (m_window.AutoScaleIterations())
        {
            const int rawRecommended = Fractal::FractalEngine::RecommendMaxIterations(
                cfg.zoom, cfg.fractalType, m_window.BaseIterations());
            if (rawRecommended != cfg.maxIterations)
            {
                cfg.maxIterations = rawRecommended;
            }
        }

        cfg.edgeRefine = true;
        cfg.renderStride = 2;

        // 3. Apply transform on this VSync and queue the next predictive background render.
        if (jump)
        {
            m_window.RenderFractal(false);
        }
        else
        {
            m_window.ApplyPresentationTransform();
            if (renderer)
            {
                auto predicted = Fractal::PredictAnimationRenderConfig(
                    cfg,
                    m_zoomTargetX,
                    m_zoomTargetY,
                    m_zoomInDirection,
                    speed,
                    panBlend,
                    m_zoomPacer.PredictiveLeadSeconds());
                if (m_window.AutoScaleIterations())
                {
                    const auto predictedView = Fractal::FrameViewport(
                        predicted, m_window.CurrentPixelWidth(), m_window.CurrentPixelHeight());
                    predicted.maxIterations = Fractal::FractalEngine::RecommendMaxIterations(
                        predictedView.zoom, predicted.fractalType, m_window.BaseIterations());
                }
                renderer->Submit(predicted, false, m_window.Palette().GetLiveColorRequest());
            }
        }

        // 4. Throttle HUD text and slider updates to ~10 Hz so XAML layout never stutters VSync.
        if (now - m_lastHudUpdateTime >= std::chrono::milliseconds(100))
        {
            m_lastHudUpdateTime = now;
            m_window.UpdateHud(m_window.LastFractalTimeMs(), m_window.LastColorTimeMs());
            if (m_window.AutoScaleIterations())
            {
                m_window.SyncMaxIterationsUi(cfg.maxIterations, 10);
            }
            if (m_window.Palette().IsAnimationRunning())
            {
                m_window.Palette().SyncPhaseSliderFromOffset();
            }
        }

        if (!canContinue)
        {
            Stop();
        }
    }
}
