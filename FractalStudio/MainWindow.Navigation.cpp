#include "pch.h"
#include "MainWindow.xaml.h"
#include "FramePresentation.h"
#include "JuliaView.h"
#include "ViewportInteractionHelper.h"
#include "ViewState.h"

#include <winrt/Windows.ApplicationModel.DataTransfer.h>
#include <winrt/Windows.UI.Core.h>

#include <algorithm>
#include <chrono>

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;

namespace winrt::FractalStudio::implementation
{
    namespace
    {
        int64_t NowMonotonicMs() noexcept
        {
            return std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
        }

        bool HasNavigationModifierDown()
        {
            using winrt::Microsoft::UI::Input::InputKeyboardSource;
            using winrt::Windows::System::VirtualKey;
            using winrt::Windows::UI::Core::CoreVirtualKeyStates;
            auto isDown = [](VirtualKey key)
            {
                return (InputKeyboardSource::GetKeyStateForCurrentThread(key) & CoreVirtualKeyStates::Down) ==
                    CoreVirtualKeyStates::Down;
            };
            return isDown(VirtualKey::Control) ||
                   isDown(VirtualKey::Menu) ||
                   isDown(VirtualKey::Shift) ||
                   isDown(VirtualKey::LeftWindows) ||
                   isDown(VirtualKey::RightWindows);
        }
    }

    Fractal::NavigationSnapshot MainWindow::CaptureNavigationSnapshot() const
    {
        Fractal::NavigationSnapshot snap{};
        snap.fractalType = m_config.fractalType;
        snap.centerX = m_config.hpCenterX;
        snap.centerY = m_config.hpCenterY;
        snap.zoom = m_config.zoom;
        if (m_juliaController && m_juliaController->IsVisible())
        {
            const auto jCfg = m_juliaController->SnapshotBaseConfig(false);
            snap.juliaVisible = true;
            snap.juliaX = jCfg.juliaX;
            snap.juliaY = jCfg.juliaY;
            snap.juliaCenterX = jCfg.hpCenterX;
            snap.juliaCenterY = jCfg.hpCenterY;
            snap.juliaZoom = jCfg.zoom;
        }
        return snap;
    }

    void MainWindow::UpdateNavigationHistoryButtons()
    {
        if (m_isClosed) return;
        const bool blocked = m_exportController &&
            (m_exportController->IsBlockingExportActive() || IsModalDialogOpen());
        if (NavigateBackButton())
        {
            NavigateBackButton().IsEnabled(!blocked && m_navHistory.CanGoBack());
        }
        if (NavigateForwardButton())
        {
            NavigateForwardButton().IsEnabled(!blocked && m_navHistory.CanGoForward());
        }
    }

    void MainWindow::RecordNavigationPoint(Fractal::NavigationCommitKind kind)
    {
        if (m_isClosed || m_isRestoringNavigation) return;
        m_navHistory.Record(CaptureNavigationSnapshot(), kind, NowMonotonicMs());
        UpdateNavigationHistoryButtons();
    }

    void MainWindow::ApplyNavigationSnapshot(const Fractal::NavigationSnapshot& snapshot)
    {
        if (m_isClosed || (m_exportController &&
            (m_exportController->IsBlockingExportActive() || IsModalDialogOpen())))
        {
            return;
        }

        m_isRestoringNavigation = true;
        auto restoreGuard = MakeScopeExit([this]()
        {
            m_isRestoringNavigation = false;
            UpdateNavigationHistoryButtons();
        });

        if (m_zoomController && m_zoomController->IsAnimating())
        {
            m_zoomController->Stop(false);
        }
        if (m_juliaController)
        {
            m_juliaController->StopTravel(false);
        }
        ResetMainDrag();

        const bool typeChanged = (m_config.fractalType != snapshot.fractalType);
        m_config.fractalType = snapshot.fractalType;
        m_config.SetCenter(snapshot.centerX, snapshot.centerY);
        m_config.zoom = std::isfinite(snapshot.zoom)
            ? std::clamp(snapshot.zoom, Fractal::MinZoom, Fractal::MaxZoom)
            : 1.0;
        m_config.renderStride = 1;
        m_config.edgeRefine = true;
        m_config.juliaSet = false;

        if (typeChanged)
        {
            SyncFractalTypeChrome(snapshot.fractalType);
        }
        {
            ScopedEventSuppress suppress(m_suppressEventDepth);
            if (BookmarksComboBox()) BookmarksComboBox().SelectedIndex(-1);
        }

        if (m_autoScaleIterations)
        {
            const int recommended = Fractal::FractalEngine::RecommendMaxIterations(
                m_config.zoom, m_config.fractalType, m_baseIterations);
            m_config.maxIterations = recommended;
            SyncMaxIterationsUi(recommended);
        }

        if (m_juliaController)
        {
            m_juliaController->RestoreState(
                snapshot.juliaVisible,
                snapshot.fractalType,
                snapshot.juliaX,
                snapshot.juliaY,
                snapshot.juliaCenterX,
                snapshot.juliaCenterY,
                snapshot.juliaZoom);
        }

        if (m_zoomController)
        {
            m_zoomController->SyncTargetInputsFromCenter();
        }

        RenderFractal();
    }

    void MainWindow::NavigateBack()
    {
        if (m_isClosed || (m_exportController &&
            (m_exportController->IsBlockingExportActive() || IsModalDialogOpen())))
        {
            return;
        }
        if (const auto target = m_navHistory.GoBack())
        {
            ApplyNavigationSnapshot(*target);
        }
        else
        {
            UpdateNavigationHistoryButtons();
        }
    }

    void MainWindow::NavigateForward()
    {
        if (m_isClosed || (m_exportController &&
            (m_exportController->IsBlockingExportActive() || IsModalDialogOpen())))
        {
            return;
        }
        if (const auto target = m_navHistory.GoForward())
        {
            ApplyNavigationSnapshot(*target);
        }
        else
        {
            UpdateNavigationHistoryButtons();
        }
    }

    void MainWindow::OnNavigateBackClick(IInspectable const&, RoutedEventArgs const&)
    {
        NavigateBack();
    }

    void MainWindow::OnNavigateForwardClick(IInspectable const&, RoutedEventArgs const&)
    {
        NavigateForward();
    }

    void MainWindow::OnWindowPointerPressed(IInspectable const&, Input::PointerRoutedEventArgs const& e)
    {
        if (m_isClosed || (m_exportController &&
            (m_exportController->IsBlockingExportActive() || IsModalDialogOpen())))
        {
            return;
        }
        const auto kind = e.GetCurrentPoint(WindowRoot()).Properties().PointerUpdateKind();
        if (kind == Microsoft::UI::Input::PointerUpdateKind::XButton1Pressed)
        {
            NavigateBack();
            e.Handled(true);
        }
        else if (kind == Microsoft::UI::Input::PointerUpdateKind::XButton2Pressed)
        {
            NavigateForward();
            e.Handled(true);
        }
    }

    void MainWindow::OnWindowPreviewKeyDown(IInspectable const&, Input::KeyRoutedEventArgs const& e)
    {
        if (m_isClosed || IsModalDialogOpen() ||
            (m_exportController && m_exportController->IsBlockingExportActive()))
        {
            return;
        }
        const auto key = e.Key();
        if (key != winrt::Windows::System::VirtualKey::GoBack &&
            key != winrt::Windows::System::VirtualKey::GoForward)
        {
            return;
        }
        if (HasNavigationModifierDown())
        {
            return;
        }
        if (e.KeyStatus().WasKeyDown)
        {
            e.Handled(true);
            return;
        }
        if (key == winrt::Windows::System::VirtualKey::GoBack)
        {
            NavigateBack();
        }
        else
        {
            NavigateForward();
        }
        e.Handled(true);
    }

    void MainWindow::OnWindowDragOver(IInspectable const&, DragEventArgs const& e)
    {
        if (m_isClosed || (m_exportController &&
            (m_exportController->IsBlockingExportActive() || IsModalDialogOpen())))
        {
            e.AcceptedOperation(winrt::Windows::ApplicationModel::DataTransfer::DataPackageOperation::None);
            if (DropTargetOverlay()) DropTargetOverlay().Visibility(Visibility::Collapsed);
            return;
        }

        auto dataView = e.DataView();
        const bool canAccept = dataView && (
            dataView.Contains(winrt::Windows::ApplicationModel::DataTransfer::StandardDataFormats::StorageItems()) ||
            dataView.Contains(winrt::Windows::ApplicationModel::DataTransfer::StandardDataFormats::Text()));

        if (canAccept)
        {
            e.AcceptedOperation(winrt::Windows::ApplicationModel::DataTransfer::DataPackageOperation::Copy);
            if (auto ui = e.DragUIOverride())
            {
                ui.Caption(L"Load fractal view or palette");
                ui.IsCaptionVisible(true);
                ui.IsGlyphVisible(true);
            }
            if (DropTargetOverlay()) DropTargetOverlay().Visibility(Visibility::Visible);
        }
        else
        {
            e.AcceptedOperation(winrt::Windows::ApplicationModel::DataTransfer::DataPackageOperation::None);
            if (DropTargetOverlay()) DropTargetOverlay().Visibility(Visibility::Collapsed);
        }
    }

    void MainWindow::OnWindowDragLeave(IInspectable const&, DragEventArgs const&)
    {
        if (DropTargetOverlay()) DropTargetOverlay().Visibility(Visibility::Collapsed);
    }

    void MainWindow::ApplyZoom(
        double factor,
        double pivotX,
        double pivotY,
        Fractal::NavigationCommitKind commitKind)
    {
        if (m_currentPixelWidth <= 0 || m_currentPixelHeight <= 0) return;
        if (m_zoomController->IsAnimating()) m_zoomController->Stop(false);

        Fractal::FractalEngine::ZoomViewport(m_config, factor, pivotX, pivotY);
        m_zoomController->SyncTargetInputsFromCenter();

        if (m_autoScaleIterations)
        {
            const int recommended = Fractal::FractalEngine::RecommendMaxIterations(
                m_config.zoom, m_config.fractalType, m_baseIterations);
            m_config.maxIterations = recommended;
            SyncMaxIterationsUi(recommended);
        }

        RecordNavigationPoint(commitKind);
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

        if (release.hasMoved)
        {
            RecordNavigationPoint(Fractal::NavigationCommitKind::Discrete);
        }

        if (release.wasClick && m_juliaController->IsVisible() && m_hasPresentation)
        {
            const double px = Fractal::DipCanvasToPhysicalCanvas(release.dipPosition.X, m_rasterScale);
            const double py = Fractal::DipCanvasToPhysicalCanvas(release.dipPosition.Y, m_rasterScale);
            const auto [x, y] = Fractal::ViewportPoint(PresentationCamera(), px, py);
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
            ApplyZoom(factor, pivotPx, pivotPy, Fractal::NavigationCommitKind::CoalescedZoom);
        }
    }

    void MainWindow::OnViewportDoubleTapped(IInspectable const&, Input::DoubleTappedRoutedEventArgs const& e)
    {
        double pivotPx = 0.0, pivotPy = 0.0;
        ComputeDoubleTapZoom(FractalSurface(), e, m_rasterScale, pivotPx, pivotPy);
        ApplyZoom(2.0, pivotPx, pivotPy, Fractal::NavigationCommitKind::Discrete);
    }

    void MainWindow::OnZoomInClick(IInspectable const&, RoutedEventArgs const&)
    {
        const auto [px, py] = ViewportCenterPivot(m_currentPixelWidth, m_currentPixelHeight);
        ApplyZoom(1.25, px, py, Fractal::NavigationCommitKind::CoalescedZoom);
    }

    void MainWindow::OnZoomOutClick(IInspectable const&, RoutedEventArgs const&)
    {
        const auto [px, py] = ViewportCenterPivot(m_currentPixelWidth, m_currentPixelHeight);
        ApplyZoom(0.8, px, py, Fractal::NavigationCommitKind::CoalescedZoom);
    }

    void MainWindow::OnResetViewClick(IInspectable const&, RoutedEventArgs const&)
    {
        if (m_zoomController->IsAnimating())
        {
            m_zoomController->Stop(false);
        }

        const auto& bookmarks = Fractal::GetBookmarks(m_config.fractalType);
        if (!bookmarks.empty())
        {
            ApplyBookmark(bookmarks[0], false);
            if (m_libraryController) m_libraryController->PopulateBookmarks(true);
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
        RecordNavigationPoint(Fractal::NavigationCommitKind::Discrete);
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
            if (m_activeInspectorTab == Fractal::InspectorTab::Audio && m_audioController)
            {
                m_audioController->RefreshSidebarMeter();
            }
        }
        else
        {
            SidebarBorder().Visibility(Visibility::Collapsed);
            SidebarColumn().Width(GridLength{ 0, GridUnitType::Pixel });
            OpenSidebarButton().Visibility(Visibility::Visible);
            ToggleSidebarIcon().Glyph(L"\uE89F");
        }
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
        if (IsModalDialogOpen() || m_exportController->IsBlockingExportActive()) return;
        SetFullScreen(!IsFullScreen());
        e.Handled(true);
    }

    void MainWindow::OnEscapeAcceleratorInvoked(
        Input::KeyboardAccelerator const&,
        Input::KeyboardAcceleratorInvokedEventArgs const& e)
    {
        if (IsModalDialogOpen()) return;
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

    void MainWindow::OnNavigateBackAcceleratorInvoked(
        Input::KeyboardAccelerator const&,
        Input::KeyboardAcceleratorInvokedEventArgs const& e)
    {
        if (IsModalDialogOpen() || m_exportController->IsBlockingExportActive()) return;
        NavigateBack();
        e.Handled(true);
    }

    void MainWindow::OnNavigateForwardAcceleratorInvoked(
        Input::KeyboardAccelerator const&,
        Input::KeyboardAcceleratorInvokedEventArgs const& e)
    {
        if (IsModalDialogOpen() || m_exportController->IsBlockingExportActive()) return;
        NavigateForward();
        e.Handled(true);
    }

    void MainWindow::OnPasteConfigAcceleratorInvoked(
        Input::KeyboardAccelerator const&,
        Input::KeyboardAcceleratorInvokedEventArgs const& e)
    {
        if (IsModalDialogOpen() || m_exportController->IsBlockingExportActive()) return;
        m_exportController->PasteConfigFromClipboardAsync();
        e.Handled(true);
    }

    void MainWindow::OnImportFileAcceleratorInvoked(
        Input::KeyboardAccelerator const&,
        Input::KeyboardAcceleratorInvokedEventArgs const& e)
    {
        if (IsModalDialogOpen() || m_exportController->IsBlockingExportActive()) return;
        m_exportController->ImportConfigFromFileDialogAsync();
        e.Handled(true);
    }

    void MainWindow::OnSaveBookmarkAcceleratorInvoked(
        Input::KeyboardAccelerator const&,
        Input::KeyboardAcceleratorInvokedEventArgs const& e)
    {
        if (IsModalDialogOpen() || m_exportController->IsBlockingExportActive()) return;
        if (m_libraryController) m_libraryController->SaveCurrentBookmarkAsync();
        e.Handled(true);
    }

    void MainWindow::OnAudioToggleAcceleratorInvoked(
        Input::KeyboardAccelerator const&,
        Input::KeyboardAcceleratorInvokedEventArgs const& e)
    {
        if (IsModalDialogOpen() || m_exportController->IsBlockingExportActive()) return;
        if (m_audioController) m_audioController->Toggle();
        e.Handled(true);
    }

    void MainWindow::OnSelectExploreTabAcceleratorInvoked(
        Input::KeyboardAccelerator const&,
        Input::KeyboardAcceleratorInvokedEventArgs const& e)
    {
        if (IsModalDialogOpen() || m_exportController->IsBlockingExportActive()) return;
        SelectInspectorTab(Fractal::InspectorTab::Explore, true);
        e.Handled(true);
    }

    void MainWindow::OnSelectColorTabAcceleratorInvoked(
        Input::KeyboardAccelerator const&,
        Input::KeyboardAcceleratorInvokedEventArgs const& e)
    {
        if (IsModalDialogOpen() || m_exportController->IsBlockingExportActive()) return;
        SelectInspectorTab(Fractal::InspectorTab::Color, true);
        e.Handled(true);
    }

    void MainWindow::OnSelectMotionTabAcceleratorInvoked(
        Input::KeyboardAccelerator const&,
        Input::KeyboardAcceleratorInvokedEventArgs const& e)
    {
        if (IsModalDialogOpen() || m_exportController->IsBlockingExportActive()) return;
        SelectInspectorTab(Fractal::InspectorTab::Motion, true);
        e.Handled(true);
    }

    void MainWindow::OnSelectAudioTabAcceleratorInvoked(
        Input::KeyboardAccelerator const&,
        Input::KeyboardAcceleratorInvokedEventArgs const& e)
    {
        if (IsModalDialogOpen() || m_exportController->IsBlockingExportActive()) return;
        SelectInspectorTab(Fractal::InspectorTab::Audio, true);
        e.Handled(true);
    }
}
