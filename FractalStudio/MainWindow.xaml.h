#pragma once

#include "MainWindow.g.h"
#include "AudioVisualizerController.h"
#include "BackgroundRenderer.h"
#include "ExportDialogController.h"
#include "FramePresentation.h"
#include "JuliaCompanionController.h"
#include "FractalEngine.h"
#include "NavigationHistory.h"
#include "PaletteEditorController.h"
#include "UserLibraryController.h"
#include "ViewState.h"
#include "ViewportInteractionHelper.h"
#include "ZoomAnimationController.h"

#include <winrt/Windows.UI.ViewManagement.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace winrt::FractalStudio::implementation
{
    struct MainWindow : MainWindowT<MainWindow>
    {
        MainWindow();
        ~MainWindow();

        // Optional Julia companion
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

        // Window-level drag & drop and mouse side-button navigation
        void OnWindowDragOver(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::DragEventArgs const& e);
        void OnWindowDragLeave(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::DragEventArgs const& e);
        void OnWindowDrop(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::DragEventArgs const& e);
        void OnWindowPointerPressed(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& e);
        void OnWindowPreviewKeyDown(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Input::KeyRoutedEventArgs const& e);

        // Viewport interaction
        void OnViewportSizeChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::SizeChangedEventArgs const& e);
        void OnViewportPointerPressed(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& e);
        void OnViewportPointerMoved(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& e);
        void OnViewportPointerReleased(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& e);
        void OnViewportPointerWheelChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& e);
        void OnViewportDoubleTapped(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Input::DoubleTappedRoutedEventArgs const& e);

        // Overlay & HUD buttons
        void OnNavigateBackClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnNavigateForwardClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnOverlayZoomToggleClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnOverlayAudioToggleClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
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

        // Sidebar panel visibility, tabs & app appearance
        void OnThemeSystemClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnThemeLightClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnThemeDarkClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnInspectorTabSelectionChanged(winrt::Microsoft::UI::Xaml::Controls::SelectorBar const& sender, winrt::Microsoft::UI::Xaml::Controls::SelectorBarSelectionChangedEventArgs const& e);
        void OnActiveZoomPillClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnActiveZoomStopClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnActiveAudioPillClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnActiveAudioStopClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnActiveColorCyclePillClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnActiveColorCycleStopClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnActiveJuliaTourPillClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnActiveJuliaTourStopClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnCloseSidebarClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnOpenSidebarClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnToggleSidebarClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);

        // Full screen mode & keyboard shortcuts
        void OnToggleFullScreenClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnFullScreenAcceleratorInvoked(winrt::Microsoft::UI::Xaml::Input::KeyboardAccelerator const& sender, winrt::Microsoft::UI::Xaml::Input::KeyboardAcceleratorInvokedEventArgs const& e);
        void OnEscapeAcceleratorInvoked(winrt::Microsoft::UI::Xaml::Input::KeyboardAccelerator const& sender, winrt::Microsoft::UI::Xaml::Input::KeyboardAcceleratorInvokedEventArgs const& e);
        void OnNavigateBackAcceleratorInvoked(winrt::Microsoft::UI::Xaml::Input::KeyboardAccelerator const& sender, winrt::Microsoft::UI::Xaml::Input::KeyboardAcceleratorInvokedEventArgs const& e);
        void OnNavigateForwardAcceleratorInvoked(winrt::Microsoft::UI::Xaml::Input::KeyboardAccelerator const& sender, winrt::Microsoft::UI::Xaml::Input::KeyboardAcceleratorInvokedEventArgs const& e);
        void OnPasteConfigAcceleratorInvoked(winrt::Microsoft::UI::Xaml::Input::KeyboardAccelerator const& sender, winrt::Microsoft::UI::Xaml::Input::KeyboardAcceleratorInvokedEventArgs const& e);
        void OnImportFileAcceleratorInvoked(winrt::Microsoft::UI::Xaml::Input::KeyboardAccelerator const& sender, winrt::Microsoft::UI::Xaml::Input::KeyboardAcceleratorInvokedEventArgs const& e);
        void OnSaveBookmarkAcceleratorInvoked(winrt::Microsoft::UI::Xaml::Input::KeyboardAccelerator const& sender, winrt::Microsoft::UI::Xaml::Input::KeyboardAcceleratorInvokedEventArgs const& e);
        void OnAudioToggleAcceleratorInvoked(winrt::Microsoft::UI::Xaml::Input::KeyboardAccelerator const& sender, winrt::Microsoft::UI::Xaml::Input::KeyboardAcceleratorInvokedEventArgs const& e);
        void OnSelectExploreTabAcceleratorInvoked(winrt::Microsoft::UI::Xaml::Input::KeyboardAccelerator const& sender, winrt::Microsoft::UI::Xaml::Input::KeyboardAcceleratorInvokedEventArgs const& e);
        void OnSelectColorTabAcceleratorInvoked(winrt::Microsoft::UI::Xaml::Input::KeyboardAccelerator const& sender, winrt::Microsoft::UI::Xaml::Input::KeyboardAcceleratorInvokedEventArgs const& e);
        void OnSelectMotionTabAcceleratorInvoked(winrt::Microsoft::UI::Xaml::Input::KeyboardAccelerator const& sender, winrt::Microsoft::UI::Xaml::Input::KeyboardAcceleratorInvokedEventArgs const& e);
        void OnSelectAudioTabAcceleratorInvoked(winrt::Microsoft::UI::Xaml::Input::KeyboardAccelerator const& sender, winrt::Microsoft::UI::Xaml::Input::KeyboardAcceleratorInvokedEventArgs const& e);

        // Sidebar parameters
        void OnFractalTypeSelectionChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const& e);
        void OnBookmarkSelectionChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const& e);
        winrt::Windows::Foundation::IAsyncAction OnSaveBookmarkClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        winrt::Windows::Foundation::IAsyncAction OnManageBookmarksClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnIterationsSliderChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::Primitives::RangeBaseValueChangedEventArgs const& e);
        void OnAutoIterationsToggleChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnSmoothToggleChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnColoringModeSelectionChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const& e);
        void OnInteriorColoringSelectionChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const& e);

        // Color theme & live tuning
        void OnThemePresetSelectionChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const& e);
        void OnGradientInterpolationSelectionChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const& e);
        winrt::Windows::Foundation::IAsyncAction OnSavePaletteClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        winrt::Windows::Foundation::IAsyncAction OnManagePalettesClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnRandomizePaletteClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        winrt::Windows::Foundation::IAsyncAction OnImportPaletteClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnApplyCosinePresetClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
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

        // Audio-Reactive Visualizer controls
        void OnAudioReactiveToggled(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnAudioSourceSelectionChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const& e);
        void OnAudioRefreshSourcesClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        void OnAudioPresetSelectionChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const& e);
        void OnAudioSensitivitySliderChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::Primitives::RangeBaseValueChangedEventArgs const& e);
        void OnAudioSmoothingSliderChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::Primitives::RangeBaseValueChangedEventArgs const& e);
        void OnAudioTargetSliderChanged(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::Controls::Primitives::RangeBaseValueChangedEventArgs const& e);
        void OnViewportSpectrumToggled(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);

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
        winrt::Windows::Foundation::IAsyncAction OnPasteConfigClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);
        winrt::Windows::Foundation::IAsyncAction OnImportConfigClick(winrt::Windows::Foundation::IInspectable const& sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const& e);

        // Internal coordinator API used by controllers
        auto GetWeak() noexcept { return get_weak(); }
        auto GetStrong() noexcept { return get_strong(); }

        bool IsClosed() const noexcept { return m_isClosed; }
        bool IsSuppressingEvents() const noexcept { return m_suppressEventDepth > 0; }
        int& SuppressEventDepth() noexcept { return m_suppressEventDepth; }
        double RasterizationScale() const noexcept { return m_rasterScale; }
        int CurrentPixelWidth() const noexcept { return m_currentPixelWidth; }
        int CurrentPixelHeight() const noexcept { return m_currentPixelHeight; }
        bool IsSidebarVisible() const noexcept { return m_isSidebarVisible; }
        bool IsAudioTabVisible() const noexcept { return m_isSidebarVisible && m_activeInspectorTab == Fractal::InspectorTab::Audio; }
        Fractal::InspectorTab ActiveInspectorTab() const noexcept { return m_activeInspectorTab; }
        void SelectInspectorTab(Fractal::InspectorTab tab, bool openSidebarIfClosed = false);
        void SyncInspectorStatusIndicators();
        bool AutoScaleIterations() const noexcept { return m_autoScaleIterations; }
        int BaseIterations() const noexcept { return m_baseIterations; }
        bool IsHighContrast() const;
        bool IsEffectiveDarkTheme() const;
        winrt::Microsoft::UI::Xaml::Media::Brush ResolveThemeBrush(wchar_t const* resourceKey) const;
        bool IsModalDialogOpen() const noexcept;
        HWND RequireWindowHandle();

        Fractal::FractalConfig& Config() noexcept { return m_config; }
        const Fractal::FractalConfig& Config() const noexcept { return m_config; }
        const Fractal::FractalConfig& DisplayedConfig() const noexcept { return m_displayedConfig; }
        const std::vector<float>& Iterations() const noexcept { return m_iterations; }
        const std::vector<Fractal::SubpixelSamples>& SubpixelSamples() const noexcept { return m_subpixelSamples; }
        winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap const& MainBitmap() const noexcept { return m_bitmap; }
        bool HasCurrentFrame() const noexcept { return m_hasCurrentFrame; }
        bool HasPresentation() const noexcept { return m_hasPresentation; }
        double LastFractalTimeMs() const noexcept { return m_lastFractalTimeMs; }
        double LastColorTimeMs() const noexcept { return m_lastColorTimeMs; }
        Fractal::BackgroundRenderer* MainRenderer() noexcept { return m_renderer.get(); }

        PaletteEditorController& Palette() noexcept { return *m_paletteController; }
        ZoomAnimationController& Zoom() noexcept { return *m_zoomController; }
        JuliaCompanionController& Julia() noexcept { return *m_juliaController; }
        ExportDialogController& Export() noexcept { return *m_exportController; }
        UserLibraryController& Library() noexcept { return *m_libraryController; }
        AudioVisualizerController& Audio() noexcept { return *m_audioController; }

        Fractal::FractalConfig PresentationCamera() const;
        void ApplyPresentationTransform();
        void CommitStagedMainFrame(
            const Fractal::RenderResult& result,
            std::vector<float>& iterations,
            std::vector<Fractal::SubpixelSamples>& samples,
            std::vector<uint32_t>& pixels);
        void RenderFractal(bool continueAnimation = false);
        void CancelMainRender();
        void ResetMainDrag();
        void UpdateHud(double fractalTimeMs, double colorTimeMs);
        void SyncMaxIterationsUi(int value, int sliderThreshold = 0);
        void ApplyBuiltInBookmarkSelection(const Fractal::BookmarkLocation& bookmark);
        void ApplyImportedViewState(
            const Fractal::ViewState& state,
            bool loadedIterations,
            wchar_t const* successMessage,
            bool applyPalette = true);
        void RecordNavigationPoint(Fractal::NavigationCommitKind kind);
        void NavigateBack();
        void NavigateForward();
        void UpdateNavigationHistoryButtons();
        void UpdatePlayStopVisual(
            winrt::Microsoft::UI::Xaml::Controls::FontIcon const& icon,
            winrt::Microsoft::UI::Xaml::UIElement const& button,
            bool running,
            wchar_t const* startTooltip,
            wchar_t const* stopTooltip,
            wchar_t const* startAutoName = nullptr,
            wchar_t const* stopAutoName = nullptr) const;
        void CopyTextToClipboard(
            std::wstring const& text,
            winrt::Microsoft::UI::Xaml::Controls::TextBlock const& statusTarget,
            wchar_t const* successMessage);
        std::unique_ptr<Fractal::BackgroundRenderer> CreateBackgroundRenderer(
            std::function<void(MainWindow&)> onCompleted);

    private:
        bool QuerySystemDarkTheme() const;
        void ApplyAppTheme(Fractal::AppTheme theme);
        void SyncWindowThemeVisuals();
        double QueryRasterizationScale();
        void OnRasterizationScaleChanged();
        void UpdateMainViewportMetrics();
        void UploadOrRecolorMainFrame(const Fractal::RenderResult& result);

        void InitializeControls();
        void PopulateBookmarks();
        void SyncFractalTypeChrome(Fractal::FractalType type);
        void ApplyBookmark(const Fractal::BookmarkLocation& bookmark, bool selectComboIndex = false, int comboIndex = 0);
        Fractal::NavigationSnapshot CaptureNavigationSnapshot() const;
        void ApplyNavigationSnapshot(const Fractal::NavigationSnapshot& snapshot);
        void OnRenderCompleted();
        void ApplyZoom(
            double factor,
            double centerPivotX,
            double centerPivotY,
            Fractal::NavigationCommitKind commitKind = Fractal::NavigationCommitKind::CoalescedZoom);
        void SetSidebarVisible(bool visible);
        void SetFullScreen(bool fullScreen);
        bool IsFullScreen();

        // Cohesive subsystem controllers (initialized in MainWindow constructor body to avoid C4355)
        std::unique_ptr<PaletteEditorController> m_paletteController;
        std::unique_ptr<ZoomAnimationController> m_zoomController;
        std::unique_ptr<JuliaCompanionController> m_juliaController;
        std::unique_ptr<ExportDialogController> m_exportController;
        std::unique_ptr<UserLibraryController> m_libraryController;
        std::unique_ptr<AudioVisualizerController> m_audioController;

        // Main viewport render & presentation state
        std::unique_ptr<Fractal::BackgroundRenderer> m_renderer;
        Fractal::FractalConfig m_config;
        Fractal::FractalConfig m_displayedConfig;
        Fractal::FractalConfig m_presentedCamera;
        std::vector<float> m_iterations;
        std::vector<Fractal::SubpixelSamples> m_subpixelSamples;
        std::vector<uint32_t> m_displayedPixels;
        winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap m_bitmap{ nullptr };
        ViewportDragState m_mainDrag{};

        // Bounded Back/Forward navigation history
        Fractal::NavigationHistory m_navHistory{};
        bool m_isRestoringNavigation{ false };

        bool m_hasCurrentFrame{ false };
        bool m_hasPresentation{ false };
        bool m_centerPointInitialized{ false };
        double m_viewportDipWidth{ 0.0 };
        double m_viewportDipHeight{ 0.0 };
        double m_imageElementDipWidth{ 0.0 };
        double m_imageElementDipHeight{ 0.0 };
        double m_rasterScale{ 1.0 };
        int m_currentPixelWidth{ 800 };
        int m_currentPixelHeight{ 600 };
        double m_lastFractalTimeMs{ 0.0 };
        double m_lastColorTimeMs{ 0.0 };

        // Iteration settings
        bool m_autoScaleIterations{ true };
        int m_baseIterations{ 500 };

        // Window chrome, theme, DPI & lifecycle state
        bool m_isSidebarVisible{ true };
        bool m_sidebarVisibleBeforeFullScreen{ true };
        Fractal::InspectorTab m_activeInspectorTab{ Fractal::InspectorTab::Explore };
        HWND m_hwnd{ nullptr };
        Fractal::AppTheme m_appTheme{ Fractal::AppTheme::System };
        winrt::Windows::UI::ViewManagement::UISettings m_uiSettings{ nullptr };
        winrt::Windows::UI::ViewManagement::UISettings::ColorValuesChanged_revoker m_colorValuesChangedRevoker{};
        winrt::Windows::UI::ViewManagement::AccessibilitySettings m_accessibilitySettings{ nullptr };
        winrt::Windows::UI::ViewManagement::AccessibilitySettings::HighContrastChanged_revoker m_highContrastChangedRevoker{};
        winrt::Microsoft::UI::Xaml::XamlRoot::Changed_revoker m_xamlRootChangedRevoker{};
        int m_suppressEventDepth{ 0 };
        bool m_isClosed{ false };
    };
}

namespace winrt::FractalStudio::factory_implementation
{
    struct MainWindow : MainWindowT<MainWindow, implementation::MainWindow>
    {
    };
}
