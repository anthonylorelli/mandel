#pragma once

#include "BackgroundRenderer.h"
#include "FramePresentation.h"
#include "FractalEngine.h"

#include <winrt/Microsoft.UI.Xaml.Media.h>

#include <chrono>
#include <cstdint>
#include <vector>

namespace winrt::FractalStudio::implementation
{
    struct MainWindow;

    class ZoomAnimationController
    {
    public:
        explicit ZoomAnimationController(MainWindow& window) noexcept;

        void Shutdown();

        bool IsAnimating() const noexcept { return m_isZoomAnimating; }
        bool IsZoomInDirection() const noexcept { return m_zoomInDirection; }
        bool IsAutoPickTarget() const noexcept { return m_autoPickInterestingTarget; }
        double ZoomSpeed() const noexcept { return m_zoomSpeed; }
        const Fractal::BigFloat& TargetX() const noexcept { return m_zoomTargetX; }
        const Fractal::BigFloat& TargetY() const noexcept { return m_zoomTargetY; }
        winrt::hstring const& TargetXText() const noexcept { return m_targetXText; }
        winrt::hstring const& TargetYText() const noexcept { return m_targetYText; }

        void ClearStagedFrame() noexcept { m_stagedFrame.hasFrame = false; }
        void MarkHudUpdatedNow() noexcept { m_lastHudUpdateTime = std::chrono::steady_clock::now(); }
        bool TryStageCompletedFrame(Fractal::BackgroundRenderer& renderer);

        void OnRendering();
        void Start();
        void Stop(bool renderFinalFrame = true);
        void Toggle();
        void PickAndApplyRandomTarget();
        void SyncTargetInputsFromCenter();
        void SyncManualTargetVisibility();
        void UpdateTargetTextBoxes();
        void SetZoomDirection(bool zoomIn);
        void OnRandomTargetToggleChanged();
        void OnZoomSpeedChanged(double newSpeed);

    private:
        struct StagedZoomFrame
        {
            bool hasFrame{ false };
            Fractal::RenderResult result{};
            std::vector<float> iterations;
            std::vector<Fractal::SubpixelSamples> samples;
            std::vector<uint32_t> pixels;
        };

        MainWindow& m_window;
        StagedZoomFrame m_stagedFrame;
        Fractal::ZoomMotionPacer m_zoomPacer{};
        winrt::Microsoft::UI::Xaml::Media::CompositionTarget::Rendering_revoker m_renderingRevoker{};

        bool m_isZoomAnimating{ false };
        bool m_zoomInDirection{ true };
        bool m_autoPickInterestingTarget{ false };
        bool m_hasActiveRandomTarget{ false };
        double m_zoomSpeed{ 1.0 };
        double m_retargetPanProgress{ 1.0 };
        int m_framesSinceRetarget{ 0 };
        Fractal::BigFloat m_zoomTargetX{ -0.75 };
        Fractal::BigFloat m_zoomTargetY{ 0.0 };
        winrt::hstring m_targetXText;
        winrt::hstring m_targetYText;
        std::chrono::steady_clock::time_point m_lastZoomFrameTime{};
        std::chrono::steady_clock::time_point m_lastHudUpdateTime{};
    };
}
