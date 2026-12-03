#include "pch.h"
#include "MainWindow.xaml.h"
#include "FramePresentation.h"
#include "JuliaView.h"
#include "ViewportInteractionHelper.h"
#include "ViewState.h"

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;

namespace winrt::MandelbrotViewer::implementation
{
    void MainWindow::ApplyZoom(double factor, double pivotX, double pivotY)
    {
        if (m_currentPixelWidth <= 0 || m_currentPixelHeight <= 0) return;
        if (m_zoomController->IsAnimating()) m_zoomController->Stop(false);

        Mandelbrot::MandelbrotEngine::ZoomViewport(m_config, factor, pivotX, pivotY);
        m_zoomController->SyncTargetInputsFromCenter();

        if (m_autoScaleIterations)
        {
            const int recommended = Mandelbrot::MandelbrotEngine::RecommendMaxIterations(
                m_config.zoom, m_config.fractalType, m_baseIterations);
            m_config.maxIterations = recommended;
            SyncMaxIterationsUi(recommended);
        }

        RenderFractal();
    }

    void MainWindow::OnViewportPointerPressed(IInspectable const&, Input::PointerRoutedEventArgs const& e)
    {
        BeginViewportDrag(m_mainDrag, FractalSurface(), e, m_config, [this]()
        {
            if (m_zoomController->IsAnimating()) m_zoomController->Stop();
        });
    }

    void MainWindow::OnViewportPointerMoved(IInspectable const&, Input::PointerRoutedEventArgs const& e)
    {
        if (m_currentPixelWidth <= 0 || m_currentPixelHeight <= 0) return;
        const auto move = UpdateViewportDrag(
            m_mainDrag, FractalSurface(), e, m_config, m_rasterScale, 9.0);
        if (!move.moved) return;

        m_zoomController->SyncTargetInputsFromCenter();
        if (!m_zoomController->IsAnimating())
        {
            m_config.renderStride = (m_config.zoom >= 1e8 || m_lastFractalTimeMs > 20.0) ? 2 : 1;
            m_config.edgeRefine = true;
        }

        RenderFractal();
    }

    void MainWindow::OnViewportPointerReleased(IInspectable const&, Input::PointerRoutedEventArgs const& e)
    {
        const auto release = EndViewportDrag(m_mainDrag, FractalSurface(), e);
        if (!release.wasDragging) return;

        if (release.wasClick && m_juliaController->IsVisible() && m_hasPresentation)
        {
            const double px = Mandelbrot::DipCanvasToPhysicalCanvas(release.dipPosition.X, m_rasterScale);
            const double py = Mandelbrot::DipCanvasToPhysicalCanvas(release.dipPosition.Y, m_rasterScale);
            const auto [x, y] = Mandelbrot::ViewportPoint(PresentationCamera(), px, py);
            m_juliaController->SelectParameter(x, y);
        }

        if (!m_zoomController->IsAnimating() && m_config.renderStride > 1)
        {
            m_config.renderStride = 1;
            m_config.edgeRefine = true;
            RenderFractal();
        }
    }

    void MainWindow::OnViewportPointerWheelChanged(IInspectable const&, Input::PointerRoutedEventArgs const& e)
    {
        double factor = 1.0, pivotPx = 0.0, pivotPy = 0.0;
        if (ComputeWheelZoom(FractalSurface(), e, m_rasterScale, factor, pivotPx, pivotPy))
        {
            ApplyZoom(factor, pivotPx, pivotPy);
        }
    }

    void MainWindow::OnViewportDoubleTapped(IInspectable const&, Input::DoubleTappedRoutedEventArgs const& e)
    {
        double pivotPx = 0.0, pivotPy = 0.0;
        ComputeDoubleTapZoom(FractalSurface(), e, m_rasterScale, pivotPx, pivotPy);
        ApplyZoom(2.0, pivotPx, pivotPy);
    }

    void MainWindow::OnZoomInClick(IInspectable const&, RoutedEventArgs const&)
    {
        const auto [px, py] = ViewportCenterPivot(m_currentPixelWidth, m_currentPixelHeight);
        ApplyZoom(1.25, px, py);
    }

    void MainWindow::OnZoomOutClick(IInspectable const&, RoutedEventArgs const&)
    {
        const auto [px, py] = ViewportCenterPivot(m_currentPixelWidth, m_currentPixelHeight);
        ApplyZoom(0.8, px, py);
    }

    void MainWindow::OnResetViewClick(IInspectable const&, RoutedEventArgs const&)
    {
        if (m_zoomController->IsAnimating())
        {
            m_zoomController->Stop(false);
        }

        const auto& bookmarks = Mandelbrot::GetBookmarks(m_config.fractalType);
        if (!bookmarks.empty())
        {
            ApplyBookmark(bookmarks[0], true, 0);
        }
        else
        {
            m_config.SetCenter(-0.75, 0.0);
            m_config.zoom = 1.0;
            m_baseIterations = 500;
            m_config.maxIterations = 500;
            SyncMaxIterationsUi(500);
        }

        m_zoomController->SyncTargetInputsFromCenter();
        RenderFractal();
    }

    void MainWindow::SetSidebarVisible(bool visible)
    {
        m_isSidebarVisible = visible;
        if (visible)
        {
            SidebarColumn().Width(GridLength{ 380, GridUnitType::Pixel });
            SidebarBorder().Visibility(Visibility::Visible);
            OpenSidebarButton().Visibility(Visibility::Collapsed);
            ToggleSidebarIcon().Glyph(L"\uE8A0");
        }
        else
        {
            SidebarBorder().Visibility(Visibility::Collapsed);
            SidebarColumn().Width(GridLength{ 0, GridUnitType::Pixel });
            OpenSidebarButton().Visibility(Visibility::Visible);
            ToggleSidebarIcon().Glyph(L"\uE89F");
        }
    }

    void MainWindow::OnAppThemeSelectionChanged(IInspectable const&, SelectionChangedEventArgs const&)
    {
        if (IsSuppressingEvents() || !AppThemeComboBox()) return;
        const int index = AppThemeComboBox().SelectedIndex();
        const auto themes = Mandelbrot::GetAllAppThemes();
        if (index >= 0 && index < static_cast<int>(themes.size()))
        {
            ApplyAppTheme(themes[static_cast<size_t>(index)]);
        }
    }

    void MainWindow::OnThemeCycleClick(IInspectable const&, RoutedEventArgs const&)
    {
        ApplyAppTheme(Mandelbrot::CycleAppTheme(m_appTheme));
    }

    void MainWindow::OnCloseSidebarClick(IInspectable const&, RoutedEventArgs const&)
    {
        SetSidebarVisible(false);
    }

    void MainWindow::OnOpenSidebarClick(IInspectable const&, RoutedEventArgs const&)
    {
        SetSidebarVisible(true);
    }

    void MainWindow::OnToggleSidebarClick(IInspectable const&, RoutedEventArgs const&)
    {
        SetSidebarVisible(!m_isSidebarVisible);
    }

    bool MainWindow::IsFullScreen()
    {
        return AppWindow().Presenter().Kind() == winrt::Microsoft::UI::Windowing::AppWindowPresenterKind::FullScreen;
    }

    void MainWindow::SetFullScreen(bool fullScreen)
    {
        if (fullScreen == IsFullScreen()) return;

        if (fullScreen)
        {
            // Remember the panel state so it can be restored, then give the fractal the whole screen
            m_sidebarVisibleBeforeFullScreen = m_isSidebarVisible;
            SetSidebarVisible(false);

            // FullScreen presenter removes title bar, borders and covers the taskbar
            AppWindow().SetPresenter(winrt::Microsoft::UI::Windowing::AppWindowPresenterKind::FullScreen);
            ToggleFullScreenIcon().Glyph(L"\uE73F");
            ToolTipService::SetToolTip(ToggleFullScreenButton(), box_value(L"Exit Full Screen (F11 or Esc)"));
        }
        else
        {
            AppWindow().SetPresenter(winrt::Microsoft::UI::Windowing::AppWindowPresenterKind::Overlapped);
            SetSidebarVisible(m_sidebarVisibleBeforeFullScreen);
            ToggleFullScreenIcon().Glyph(L"\uE740");
            ToolTipService::SetToolTip(ToggleFullScreenButton(), box_value(L"Enter Full Screen (F11)"));
            SyncWindowThemeVisuals();
        }
    }

    void MainWindow::OnToggleFullScreenClick(IInspectable const&, RoutedEventArgs const&)
    {
        SetFullScreen(!IsFullScreen());
    }

    void MainWindow::OnFullScreenAcceleratorInvoked(
        Input::KeyboardAccelerator const&,
        Input::KeyboardAcceleratorInvokedEventArgs const& e)
    {
        if (m_exportController->IsExportDialogOpen() || m_exportController->IsBlockingExportActive()) return;
        SetFullScreen(!IsFullScreen());
        e.Handled(true);
    }

    void MainWindow::OnEscapeAcceleratorInvoked(
        Input::KeyboardAccelerator const&,
        Input::KeyboardAcceleratorInvokedEventArgs const& e)
    {
        if (m_exportController->IsExportDialogOpen()) return;
        if (m_exportController->IsBlockingExportActive())
        {
            m_exportController->OnCancelOverlayClick();
            e.Handled(true);
            return;
        }
        // Esc leaves full screen first; otherwise it toggles the controls panel
        if (IsFullScreen())
        {
            SetFullScreen(false);
        }
        else
        {
            SetSidebarVisible(!m_isSidebarVisible);
        }
        e.Handled(true);
    }
}
