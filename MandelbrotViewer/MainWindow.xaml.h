#pragma once

#include "MainWindow.g.h"
#include "MandelbrotEngine.h"
#include "PaletteSettings.h"
#include "ViewState.h"
#include "BackgroundRenderer.h"
#include "FramePresentation.h"
#include "JuliaTour.h"
#include "ImageExport.h"
#include "MovieExport.h"
#include <winrt/Windows.UI.ViewManagement.h>
#include <atomic>
#include <chrono>
#include <memory>
#include <thread>

namespace winrt::MandelbrotViewer::implementation
{
    struct MainWindow : MainWindowT<MainWindow>
    {
        MainWindow();
        ~MainWindow();

        // Optional Mandelbrot Julia companion.
        void OnJuliaViewToggled(winrt::Windows::Foundation::IInspectable const&, winrt::Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnJuliaUseCenterClick(winrt::Windows::Foundation::IInspectable const&, winrt::Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnJuliaCloseClick(winrt::Windows::Foundation::IInspectable const&, winrt::Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnJuliaTravelClick(winrt::Windows::Foundation::IInspectable const&, winrt::Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnJuliaTravelSpeedChanged(winrt::Windows::Foundation::IInspectable const&, winrt::Microsoft::UI::Xaml::Controls::Primitives::RangeBaseValueChangedEventArgs const&);
        void OnViewportLayoutSizeChanged(winrt::Windows::Foundation::IInspectable const&, winrt::Microsoft::UI::Xaml::SizeChangedEventArgs const&);
        void OnJuliaViewportSizeChanged(winrt::Windows::Foundation::IInspectable const&, winrt::Microsoft::UI::Xaml::SizeChangedEventArgs const&);
        void OnJuliaPointerPressed(winrt::Windows::Foundation::IInspectable const&, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const&);
        void OnJuliaPointerMoved(winrt::Windows::Foundation::IInspectable const&, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const&);
        void OnJuliaPointerReleased(winrt::Windows::Foundation::IInspectable const&, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const&);
        void OnJuliaPointerWheelChanged(winrt::Windows::Foundation::IInspectable const&, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const&);
        void OnJuliaDoubleTapped(winrt::Windows::Foundation::IInspectable const&, winrt::Microsoft::UI::Xaml::Input::DoubleTappedRoutedEventArgs const&);
        void OnJuliaZoomInClick(winrt::Windows::Foundation::IInspectable const&, winrt::Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnJuliaZoomOutClick(winrt::Windows::Foundation::IInspectable const&, winrt::Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnJuliaResetClick(winrt::Windows::Foundation::IInspectable const&, winrt::Microsoft::UI::Xaml::RoutedEventArgs const&);
        winrt::Windows::Foundation::IAsyncAction OnJuliaExportClick(winrt::Windows::Foundation::IInspectable const&, winrt::Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnJuliaCopyCoordsClick(winrt::Windows::Foundation::IInspectable const&, winrt::Microsoft::UI::Xaml::RoutedEventArgs const&);

        // Viewport interaction
        void OnViewportSizeChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::SizeChangedEventArgs const& e);
        void OnViewportPointerPressed(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& e);
        void OnViewportPointerMoved(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& e);
        void OnViewportPointerReleased(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& e);
        void OnViewportPointerWheelChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& e);
        void OnViewportDoubleTapped(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Input::DoubleTappedRoutedEventArgs const& e);

        // Overlay & HUD buttons
        void OnOverlayZoomToggleClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnZoomInClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnZoomOutClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnResetViewClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);

        // Animated Zoom controls
        void OnUseCurrentCenterClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnRandomTargetToggleChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnZoomDirectionInClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnZoomDirectionOutClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnZoomSpeedSliderChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::Primitives::RangeBaseValueChangedEventArgs const& e);
        void OnStartZoomClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnStopZoomClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);

        // Sidebar panel visibility & app appearance
        void OnAppThemeSelectionChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const& e);
        void OnThemeCycleClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnCloseSidebarClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnOpenSidebarClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnToggleSidebarClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);

        // Full screen mode & keyboard shortcuts
        void OnToggleFullScreenClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnFullScreenAcceleratorInvoked(winrt::Microsoft::UI::Xaml::Input::KeyboardAccelerator const& sender, winrt::Microsoft::UI::Xaml::Input::KeyboardAcceleratorInvokedEventArgs const& e);
        void OnEscapeAcceleratorInvoked(winrt::Microsoft::UI::Xaml::Input::KeyboardAccelerator const& sender, winrt::Microsoft::UI::Xaml::Input::KeyboardAcceleratorInvokedEventArgs const& e);

        // Sidebar parameters
        void OnFractalTypeSelectionChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const& e);
        void OnBookmarkSelectionChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const& e);
        void OnIterationsSliderChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::Primitives::RangeBaseValueChangedEventArgs const& e);
        void OnAutoIterationsToggleChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnSmoothToggleChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnColoringModeSelectionChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const& e);

        // Color theme & live tuning
        void OnThemePresetSelectionChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const& e);
        void OnFrequencySliderChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::Primitives::RangeBaseValueChangedEventArgs const& e);
        void OnPhaseSliderChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::Primitives::RangeBaseValueChangedEventArgs const& e);
        void OnAnimateToggleClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnInvertChecked(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnInvertUnchecked(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnHistogramToggleChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnLightingToggleChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnLightAzimuthSliderChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::Primitives::RangeBaseValueChangedEventArgs const& e);
        void OnLightElevationSliderChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::Primitives::RangeBaseValueChangedEventArgs const& e);
        void OnLightStrengthSliderChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::Primitives::RangeBaseValueChangedEventArgs const& e);

        // Custom Gradient Editor
        void OnStopSelectionChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const& e);
        void OnAddStopClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnRemoveStopClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnStopPositionSliderChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::Primitives::RangeBaseValueChangedEventArgs const& e);
        void OnStopColorChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::Primitives::RangeBaseValueChangedEventArgs const& e);

        // Export & Share
        winrt::Windows::Foundation::IAsyncAction OnExportMovieClick(winrt::Windows::Foundation::IInspectable const&, winrt::Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnMovieCancelClick(winrt::Windows::Foundation::IInspectable const&, winrt::Microsoft::UI::Xaml::RoutedEventArgs const&);
        winrt::Windows::Foundation::IAsyncAction OnExportImageClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnCopyCoordsClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);

    private:
        struct ScopedEventSuppress
        {
            int& depth;
            explicit ScopedEventSuppress(int& d) noexcept : depth(d) { ++depth; }
            ~ScopedEventSuppress() noexcept { --depth; }
            ScopedEventSuppress(const ScopedEventSuppress&) = delete;
            ScopedEventSuppress& operator=(const ScopedEventSuppress&) = delete;
        };

        bool IsSuppressingEvents() const noexcept { return m_suppressEventDepth > 0; }
        static winrt::hstring FormatFloat(double val, int precision = 2);
        static winrt::hstring FormatZoom(double zoom);
        void UpdatePlayStopVisual(
            winrt::Microsoft::UI::Xaml::Controls::FontIcon const& icon,
            winrt::Microsoft::UI::Xaml::UIElement const& button,
            bool running,
            wchar_t const* startTooltip,
            wchar_t const* stopTooltip,
            wchar_t const* startAutoName = nullptr,
            wchar_t const* stopAutoName = nullptr) const;
        bool QuerySystemDarkTheme() const;
        bool IsEffectiveDarkTheme() const;
        void ApplyAppTheme(Mandelbrot::AppTheme theme);
        void SyncWindowThemeVisuals();
        std::unique_ptr<Mandelbrot::BackgroundRenderer> CreateBackgroundRenderer(void (MainWindow::*onCompleted)());
        void SyncMaxIterationsUi(int value, int sliderThreshold = 0);
        void ApplyBookmark(const Mandelbrot::BookmarkLocation& bookmark, bool selectComboIndex = false, int comboIndex = 0);
        void CopyTextToClipboard(
            std::wstring const& text,
            winrt::Microsoft::UI::Xaml::Controls::TextBlock const& statusTarget,
            wchar_t const* successMessage);

        bool IsBlockingExportActive() const noexcept { return m_movieExporter != nullptr || m_imageExporter != nullptr; }
        bool IsExportDialogOpen() const noexcept { return m_movieSetup || m_imageExporting; }
        void UpdateExportButtonsEnabled();

        void UpdateMovieProgress();
        void UpdateImageProgress();
        void HandleImageCancelClick();
        std::unique_ptr<Mandelbrot::MovieExporter> m_movieExporter;
        winrt::Microsoft::UI::Xaml::DispatcherTimer m_movieProgressTimer{nullptr};
        bool m_movieSetup{};
        int m_movieFps{30};
        std::unique_ptr<Mandelbrot::ImageExporter> m_imageExporter;
        winrt::Microsoft::UI::Xaml::DispatcherTimer m_imageProgressTimer{nullptr};
        winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap m_imagePreviewBitmap{nullptr};
        int m_imageExportWidth{0};
        int m_imageExportHeight{0};
        bool m_imageExportJulia{false};
        bool m_imageCancelRequested{false};
        void InitializeControls();
        void PopulateBookmarks();
        void RenderFractal(bool continueAnimation = false);
        void OnRenderCompleted();
        void OnZoomRendering();
        Mandelbrot::MandelbrotConfig PresentationCamera() const;
        void ApplyPresentationTransform();
        void UploadPixelsToBitmap(winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap const& bitmap,
            const std::vector<uint32_t>& pixels);
        std::shared_ptr<const Mandelbrot::RenderColorRequest> GetLiveColorRequest();
        void StartShaderWarmup();
        void StopShaderWarmup(bool join = true);
        void RecolorBuffer(bool includeJulia = true);
        void RecolorBitmap(winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap const& bitmap,
            const Mandelbrot::MandelbrotConfig& config, const std::vector<float>& iterations,
            const std::vector<Mandelbrot::SubpixelSamples>& samples);
        void SelectJuliaParameter(const Mandelbrot::BigFloat& x, const Mandelbrot::BigFloat& y);
        void RenderJulia(bool continueTravel = false);
        void StartJuliaTravel();
        void StopJuliaTravel(bool renderFinalFrame = true);
        void AdvanceJuliaTravel();
        void UpdateJuliaTravelControls();
        void UpdateJuliaLayout();
        void UpdateJuliaParameterReadout(const Mandelbrot::MandelbrotConfig& config);
        void RefreshJuliaSettings();
        void OnJuliaRenderCompleted();
        void UpdateJuliaMarker();
        void ApplyJuliaZoom(double factor, double x, double y);
        winrt::Windows::Foundation::IAsyncAction ExportViewport(bool julia);
        void UpdateHud(double fractalTimeMs, double colorTimeMs);
        void UpdateGradientPreview();
        void PopulateStopSelector();
        void UpdateStopControlsFromSelected();
        void ApplyZoom(double factor, double centerPivotX, double centerPivotY);
        void SyncTargetInputsFromCenter();
        void UpdateTargetTextBoxes();
        void PickAndApplyRandomTarget();
        void StartZoomAnimation();
        void StopZoomAnimation(bool renderFinalFrame = true);
        void SetZoomDirection(bool zoomIn);
        void SetSidebarVisible(bool visible);
        void SetFullScreen(bool fullScreen);
        bool IsFullScreen();

        std::unique_ptr<Mandelbrot::BackgroundRenderer> m_renderer;
        std::unique_ptr<Mandelbrot::BackgroundRenderer> m_juliaRenderer;
        Mandelbrot::MandelbrotConfig m_juliaConfig;
        Mandelbrot::MandelbrotConfig m_juliaDisplayedConfig;
        std::vector<float> m_juliaIterations;
        std::vector<Mandelbrot::SubpixelSamples> m_juliaSamples;
        winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap m_juliaBitmap{ nullptr };
        bool m_juliaVisible{ false };
        bool m_juliaInitialized{ false };
        bool m_juliaSized{ false };
        bool m_juliaHasFrame{ false };
        bool m_juliaDragging{ false };
        Mandelbrot::JuliaTour m_juliaTour;
        winrt::Microsoft::UI::Xaml::DispatcherTimer m_juliaTravelTimer{ nullptr };
        bool m_juliaTraveling{ false };
        bool m_juliaTravelWaiting{ false };
        double m_juliaTravelSpeed{ 1.0 };
        std::chrono::steady_clock::time_point m_juliaTravelLastAdvance{};
        uint32_t m_juliaDragPointerId{};
        winrt::Windows::Foundation::Point m_juliaDragStart{};
        Mandelbrot::BigFloat m_juliaDragCenterX;
        Mandelbrot::BigFloat m_juliaDragCenterY;
        Mandelbrot::ColorTheme m_theme;
        Mandelbrot::MandelbrotConfig m_config;
        struct StagedZoomFrame
        {
            bool hasFrame{ false };
            Mandelbrot::RenderResult result{};
            std::vector<float> iterations;
            std::vector<Mandelbrot::SubpixelSamples> samples;
            std::vector<uint32_t> pixels;
        };

        std::vector<float> m_iterations;
        std::vector<Mandelbrot::SubpixelSamples> m_subpixelSamples;
        std::vector<uint32_t> m_displayedPixels;
        Mandelbrot::MandelbrotConfig m_displayedConfig;
        Mandelbrot::MandelbrotConfig m_presentedCamera;
        StagedZoomFrame m_stagedFrame;
        bool m_hasCurrentFrame{ false };
        bool m_hasPresentation{ false };
        bool m_centerPointInitialized{ false };
        int m_imageElementWidth{ 0 };
        int m_imageElementHeight{ 0 };

        winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap m_bitmap{ nullptr };
        winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap m_previewBitmap{ nullptr };
        winrt::Microsoft::UI::Xaml::DispatcherTimer m_animateTimer{ nullptr };
        winrt::Microsoft::UI::Xaml::Media::CompositionTarget::Rendering_revoker m_renderingRevoker{};

        Mandelbrot::ZoomMotionPacer m_zoomPacer{};
        uint64_t m_paletteVersion{ 1 };
        std::shared_ptr<const Mandelbrot::RenderColorRequest> m_cachedLiveColorRequest;
        uint64_t m_cachedLiveColorVersion{ 0 };

        bool m_isZoomAnimating{ false };
        bool m_zoomInDirection{ true };
        bool m_autoPickInterestingTarget{ false };
        bool m_hasActiveRandomTarget{ false };
        double m_zoomSpeed{ 1.0 };
        double m_retargetPanProgress{ 1.0 };
        int m_framesSinceRetarget{ 0 };
        double m_lastFractalTimeMs{ 0.0 };
        double m_lastColorTimeMs{ 0.0 };
        Mandelbrot::BigFloat m_zoomTargetX{ -0.75 };
        Mandelbrot::BigFloat m_zoomTargetY{ 0.0 };
        std::chrono::steady_clock::time_point m_lastZoomFrameTime{};
        std::chrono::steady_clock::time_point m_lastHudUpdateTime{};

        bool m_shaderWarmupStarted{ false };
        std::atomic<bool> m_shaderWarmupCancel{ false };
        std::thread m_shaderWarmupThread;

        bool m_isDragging{ false };
        bool m_dragHasMoved{ false };
        uint32_t m_dragPointerId{ 0 };
        winrt::Windows::Foundation::Point m_dragStartPoint{ 0, 0 };
        Mandelbrot::BigFloat m_dragStartHpCenterX{ -0.75 };
        Mandelbrot::BigFloat m_dragStartHpCenterY{ 0.0 };

        bool m_autoScaleIterations{ true };
        int m_baseIterations{ 500 };

        bool m_isSidebarVisible{ true };
        bool m_sidebarVisibleBeforeFullScreen{ true };
        HWND m_hwnd{ nullptr };
        Mandelbrot::AppTheme m_appTheme{ Mandelbrot::AppTheme::System };
        winrt::Windows::UI::ViewManagement::UISettings m_uiSettings{ nullptr };
        winrt::Windows::UI::ViewManagement::UISettings::ColorValuesChanged_revoker m_colorValuesChangedRevoker{};
        winrt::Windows::UI::ViewManagement::AccessibilitySettings m_accessibilitySettings{ nullptr };
        winrt::Windows::UI::ViewManagement::AccessibilitySettings::HighContrastChanged_revoker m_highContrastChangedRevoker{};
        int m_suppressEventDepth{ 0 };
        bool m_isClosed{ false };
        bool m_imageExporting{ false };
        winrt::hstring m_targetXText;
        winrt::hstring m_targetYText;
        float m_frequency{ 1.0f };
        float m_phaseOffset{ 0.0f };
        bool m_invertColors{ false };
        uint32_t m_interiorColor{ 0xFF000000 };
        bool m_histogramEqualize{ false };
        Mandelbrot::DirectionalLightingParams m_lighting{};
        int m_currentPixelWidth{ 800 };
        int m_currentPixelHeight{ 600 };
    };
}

namespace winrt::MandelbrotViewer::factory_implementation
{
    struct MainWindow : MainWindowT<MainWindow, implementation::MainWindow>
    {
    };
}
