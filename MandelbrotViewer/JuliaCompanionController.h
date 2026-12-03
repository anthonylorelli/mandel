#pragma once

#include "BackgroundRenderer.h"
#include "JuliaTour.h"
#include "MandelbrotEngine.h"
#include "ViewportInteractionHelper.h"

#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>

#include <chrono>
#include <memory>
#include <vector>

namespace winrt::MandelbrotViewer::implementation
{
    struct MainWindow;

    class JuliaCompanionController
    {
    public:
        explicit JuliaCompanionController(MainWindow& window) noexcept;

        void Shutdown();
        void CancelRender();

        bool IsVisible() const noexcept { return m_visible; }
        bool IsTraveling() const noexcept { return m_traveling; }
        bool HasFrame() const noexcept { return m_hasFrame; }
        winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap const& Bitmap() const noexcept { return m_bitmap; }
        const Mandelbrot::MandelbrotConfig& DisplayedConfig() const noexcept { return m_displayedConfig; }

        void RecolorIfVisible();
        void OnViewToggled();
        void OnCloseClick();
        void OnViewportLayoutSizeChanged();
        void UpdateLayout();
        void OnUseCenterClick();
        void SelectParameter(const Mandelbrot::BigFloat& x, const Mandelbrot::BigFloat& y);
        void UpdateTravelControls();
        void OnTravelClick();
        void OnTravelSpeedChanged(double newValue);
        void StartTravel();
        void StopTravel(bool renderFinalFrame = true);
        void AdvanceTravel();
        void UpdateMarker();
        void OnViewportSizeChanged(double dipWidth, double dipHeight);
        void UpdateViewportMetrics(double rasterScale);
        void RefreshSettings();
        void Render(bool continueTravel = false);
        void OnRenderCompleted();

        // Viewport pointer & button handlers
        void OnPointerPressed(winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& e);
        void OnPointerMoved(winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& e);
        void OnPointerReleased(winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& e);
        void OnPointerWheelChanged(winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& e);
        void OnDoubleTapped(winrt::Microsoft::UI::Xaml::Input::DoubleTappedRoutedEventArgs const& e);
        void OnZoomInClick();
        void OnZoomOutClick();
        void OnResetClick();
        void OnCopyCoordsClick();

    private:
        void UpdateParameterReadout(const Mandelbrot::MandelbrotConfig& config);
        void ApplyZoom(double factor, double pivotPx, double pivotPy);

        MainWindow& m_window;
        std::unique_ptr<Mandelbrot::BackgroundRenderer> m_renderer;
        Mandelbrot::MandelbrotConfig m_config;
        Mandelbrot::MandelbrotConfig m_displayedConfig;
        std::vector<float> m_iterations;
        std::vector<Mandelbrot::SubpixelSamples> m_samples;
        winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap m_bitmap{ nullptr };
        bool m_visible{ false };
        bool m_initialized{ false };
        bool m_sized{ false };
        bool m_hasFrame{ false };
        double m_dipWidth{ 0.0 };
        double m_dipHeight{ 0.0 };
        ViewportDragState m_drag{};
        Mandelbrot::JuliaTour m_tour;
        winrt::Microsoft::UI::Xaml::DispatcherTimer m_travelTimer{ nullptr };
        bool m_traveling{ false };
        bool m_travelWaiting{ false };
        double m_travelSpeed{ 1.0 };
        std::chrono::steady_clock::time_point m_travelLastAdvance{};
    };
}
