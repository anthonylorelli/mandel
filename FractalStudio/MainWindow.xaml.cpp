#include "pch.h"
#include "MainWindow.xaml.h"
#include "FramePresentation.h"
#include "JuliaView.h"
#include "ViewState.h"
#include "resource.h"
#if __has_include("MainWindow.g.cpp")
#include "MainWindow.g.cpp"
#endif
#if __has_include("MainWindow.xaml.g.hpp")
#include "MainWindow.xaml.g.hpp"
#endif

#include <dwmapi.h>
#include <iomanip>
#include <sstream>
#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Windows.ApplicationModel.DataTransfer.h>

#pragma comment(lib, "dwmapi.lib")

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Media::Imaging;
using namespace winrt::Windows::Foundation::Numerics;

namespace winrt::FractalStudio::implementation
{
    bool MainWindow::IsHighContrast() const
    {
        return m_accessibilitySettings && m_accessibilitySettings.HighContrast();
    }

    bool MainWindow::IsModalDialogOpen() const noexcept
    {
        return (m_exportController && m_exportController->IsExportDialogOpen()) ||
               (m_libraryController && m_libraryController->IsDialogOpen());
    }

    HWND MainWindow::RequireWindowHandle()
    {
        if (m_hwnd) return m_hwnd;
        HWND hwnd{};
        auto windowNative = try_as<IWindowNative>();
        if (!windowNative) throw winrt::hresult_no_interface();
        check_hresult(windowNative->get_WindowHandle(&hwnd));
        return hwnd;
    }

    Media::Brush MainWindow::ResolveThemeBrush(wchar_t const* resourceKey) const
    {
        const auto app = Application::Current();
        if (!app) return nullptr;
        const auto resources = app.Resources();
        if (!resources) return nullptr;

        wchar_t const* dictKey = IsHighContrast()
            ? L"HighContrast"
            : (IsEffectiveDarkTheme() ? L"Dark" : L"Light");

        if (const auto themeDicts = resources.ThemeDictionaries())
        {
            if (const auto dictObj = themeDicts.TryLookup(box_value(dictKey)))
            {
                if (const auto dict = dictObj.try_as<ResourceDictionary>())
                {
                    if (const auto brushObj = dict.TryLookup(box_value(resourceKey)))
                    {
                        if (const auto brush = brushObj.try_as<Media::Brush>())
                        {
                            return brush;
                        }
                    }
                }
            }
        }

        if (const auto fallbackObj = resources.TryLookup(box_value(resourceKey)))
        {
            return fallbackObj.try_as<Media::Brush>();
        }
        return nullptr;
    }

    void MainWindow::UpdatePlayStopVisual(
        FontIcon const& icon,
        UIElement const& button,
        bool running,
        wchar_t const* startTooltip,
        wchar_t const* stopTooltip,
        wchar_t const* startAutoName,
        wchar_t const* stopAutoName) const
    {
        if (icon)
        {
            icon.Glyph(running ? L"\uE71A" : L"\uE768");
            if (auto brush = ResolveThemeBrush(running ? L"StopActionForegroundBrush" : L"PlayActionForegroundBrush"))
            {
                icon.Foreground(brush);
            }
        }
        if (button)
        {
            ToolTipService::SetToolTip(button, box_value(running ? stopTooltip : startTooltip));
            if (startAutoName && stopAutoName)
            {
                Automation::AutomationProperties::SetName(button, running ? stopAutoName : startAutoName);
            }
        }
    }

    bool MainWindow::QuerySystemDarkTheme() const
    {
        if (m_uiSettings)
        {
            const auto bg = m_uiSettings.GetColorValue(
                winrt::Windows::UI::ViewManagement::UIColorType::Background);
            return Fractal::IsSystemBackgroundDark(bg.R, bg.G, bg.B);
        }
        return Application::Current().RequestedTheme() == ApplicationTheme::Dark;
    }

    bool MainWindow::IsEffectiveDarkTheme() const
    {
        if (IsHighContrast()) return QuerySystemDarkTheme();
        return Fractal::IsDarkAppTheme(m_appTheme, QuerySystemDarkTheme());
    }

    void MainWindow::ApplyAppTheme(Fractal::AppTheme theme)
    {
        m_appTheme = theme;
        if (WindowRoot())
        {
            const bool highContrast = IsHighContrast();
            ElementTheme targetTheme = ElementTheme::Default;
            if (!highContrast)
            {
                if (theme == Fractal::AppTheme::Light)
                {
                    targetTheme = ElementTheme::Light;
                }
                else if (theme == Fractal::AppTheme::Dark)
                {
                    targetTheme = ElementTheme::Dark;
                }
                else
                {
                    const bool systemDark = QuerySystemDarkTheme();
                    const bool appStartupDark = Application::Current().RequestedTheme() == ApplicationTheme::Dark;
                    targetTheme = (systemDark == appStartupDark)
                        ? ElementTheme::Default
                        : (systemDark ? ElementTheme::Dark : ElementTheme::Light);
                }
            }
            if (WindowRoot().RequestedTheme() != targetTheme)
            {
                WindowRoot().RequestedTheme(targetTheme);
            }
        }

        {
            ScopedEventSuppress suppress(m_suppressEventDepth);
            if (ThemeSystemMenuItem()) ThemeSystemMenuItem().IsChecked(theme == Fractal::AppTheme::System);
            if (ThemeLightMenuItem()) ThemeLightMenuItem().IsChecked(theme == Fractal::AppTheme::Light);
            if (ThemeDarkMenuItem()) ThemeDarkMenuItem().IsChecked(theme == Fractal::AppTheme::Dark);
        }

        SyncWindowThemeVisuals();
    }

    void MainWindow::SyncWindowThemeVisuals()
    {
        if (m_isClosed) return;
        const bool dark = IsEffectiveDarkTheme();

        if (auto appWindow = AppWindow())
        {
            if (winrt::Microsoft::UI::Windowing::AppWindowTitleBar::IsCustomizationSupported())
            {
                appWindow.TitleBar().PreferredTheme(
                    dark ? winrt::Microsoft::UI::Windowing::TitleBarTheme::Dark
                         : winrt::Microsoft::UI::Windowing::TitleBarTheme::Light);
            }
        }

        if (m_hwnd)
        {
            const BOOL useDark = dark ? TRUE : FALSE;
            DwmSetWindowAttribute(m_hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &useDark, sizeof(useDark));
        }

        if (ThemeCycleIcon() && ThemeMenuButton())
        {
            wchar_t const* glyph = L"\uE770";
            std::wstring tooltip = L"Appearance: ";
            tooltip += Fractal::GetAppThemeName(m_appTheme);
            if (IsHighContrast())
            {
                glyph = L"\uE770";
                tooltip += L" (High Contrast)";
            }
            else if (m_appTheme == Fractal::AppTheme::System)
            {
                glyph = L"\uE770";
                tooltip += dark ? L" (Dark)" : L" (Light)";
            }
            else if (m_appTheme == Fractal::AppTheme::Light)
            {
                glyph = L"\uE706";
            }
            else
            {
                glyph = L"\uE708";
            }
            tooltip += L" \u2014 Click to choose";
            ThemeCycleIcon().Glyph(glyph);
            ToolTipService::SetToolTip(ThemeMenuButton(), box_value(tooltip));
            Automation::AutomationProperties::SetName(ThemeMenuButton(), tooltip);
        }

        UpdatePlayStopVisual(
            OverlayPlayZoomIcon(), OverlayPlayZoomButton(), m_zoomController && m_zoomController->IsAnimating(),
            L"Start Animated Zoom", L"Stop Animated Zoom");
        UpdatePlayStopVisual(
            JuliaTravelIcon(), JuliaTravelOverlayButton(), m_juliaController && m_juliaController->IsTraveling(),
            L"Start Random Julia Tour", L"Stop Random Julia Tour",
            L"Start random Julia tour", L"Stop random Julia tour");
        SyncInspectorStatusIndicators();
        if (m_exportController) m_exportController->SyncActiveDialogTheme();
        if (m_libraryController) m_libraryController->SyncActiveDialogTheme();
        if (m_audioController) m_audioController->SyncThemeVisuals();
    }

    double MainWindow::QueryRasterizationScale()
    {
        if (WindowRoot())
        {
            if (auto xamlRoot = WindowRoot().XamlRoot())
            {
                return Fractal::SanitizeRasterizationScale(xamlRoot.RasterizationScale());
            }
        }
        if (m_hwnd)
        {
            const UINT dpi = GetDpiForWindow(m_hwnd);
            if (dpi > 0)
            {
                return Fractal::SanitizeRasterizationScale(static_cast<double>(dpi) / 96.0);
            }
        }
        return 1.0;
    }

    void MainWindow::OnRasterizationScaleChanged()
    {
        if (m_isClosed) return;
        const double newScale = QueryRasterizationScale();
        if (std::abs(newScale - m_rasterScale) <= 1e-4) return;
        m_rasterScale = newScale;
        UpdateMainViewportMetrics();
        m_juliaController->UpdateViewportMetrics(m_rasterScale);
    }

    std::unique_ptr<Fractal::BackgroundRenderer> MainWindow::CreateBackgroundRenderer(
        std::function<void(MainWindow&)> onCompleted)
    {
        auto weak = get_weak();
        auto dispatcher = DispatcherQueue();
        return std::make_unique<Fractal::BackgroundRenderer>(
            [weak, dispatcher, onCompleted = std::move(onCompleted)]()
            {
                dispatcher.TryEnqueue([weak, onCompleted]()
                {
                    if (auto window = weak.get(); window && !window->m_isClosed)
                    {
                        onCompleted(*window);
                    }
                });
            },
            Fractal::BackgroundRenderer::Compute{},
            Fractal::ExecutionMode::Gpu);
    }

    void MainWindow::SyncMaxIterationsUi(int value, int sliderThreshold)
    {
        if (!IterationsSlider() || !IterationsValueText()) return;
        const double clamped = std::clamp(
            static_cast<double>(value),
            IterationsSlider().Minimum(),
            IterationsSlider().Maximum());
        if (sliderThreshold > 0 && std::abs(static_cast<int>(IterationsSlider().Value()) - static_cast<int>(std::lround(clamped))) < sliderThreshold)
            return;
        ScopedEventSuppress suppress(m_suppressEventDepth);
        IterationsSlider().Value(clamped);
        IterationsValueText().Text(winrt::to_hstring(value));
        if (QualityExpander())
        {
            QualityExpander().Header(box_value(
                Fractal::FormatIterationsSummaryHeader(value, m_autoScaleIterations)));
        }
    }

    void MainWindow::SelectInspectorTab(Fractal::InspectorTab tab, bool openSidebarIfClosed)
    {
        if (m_isClosed) return;
        if (openSidebarIfClosed && !m_isSidebarVisible)
        {
            SetSidebarVisible(true);
        }

        m_activeInspectorTab = tab;

        if (InspectorSelectorBar())
        {
            SelectorBarItem targetItem{ nullptr };
            switch (tab)
            {
            case Fractal::InspectorTab::Color:  targetItem = ColorTabItem(); break;
            case Fractal::InspectorTab::Motion: targetItem = MotionTabItem(); break;
            case Fractal::InspectorTab::Audio:  targetItem = AudioTabItem(); break;
            case Fractal::InspectorTab::Explore:
            default:                            targetItem = ExploreTabItem(); break;
            }
            if (targetItem && InspectorSelectorBar().SelectedItem() != targetItem)
            {
                ScopedEventSuppress suppress(m_suppressEventDepth);
                InspectorSelectorBar().SelectedItem(targetItem);
            }
        }

        if (ExploreTabScrollViewer()) ExploreTabScrollViewer().Visibility(tab == Fractal::InspectorTab::Explore ? Visibility::Visible : Visibility::Collapsed);
        if (ColorTabScrollViewer()) ColorTabScrollViewer().Visibility(tab == Fractal::InspectorTab::Color ? Visibility::Visible : Visibility::Collapsed);
        if (MotionTabScrollViewer()) MotionTabScrollViewer().Visibility(tab == Fractal::InspectorTab::Motion ? Visibility::Visible : Visibility::Collapsed);
        if (AudioTabScrollViewer()) AudioTabScrollViewer().Visibility(tab == Fractal::InspectorTab::Audio ? Visibility::Visible : Visibility::Collapsed);

        if (tab == Fractal::InspectorTab::Audio && m_audioController)
        {
            m_audioController->RefreshSidebarMeter();
        }
    }

    void MainWindow::SyncInspectorStatusIndicators()
    {
        if (m_isClosed) return;

        Fractal::InspectorActiveState state{};
        state.juliaVisible = m_juliaController && m_juliaController->IsVisible();
        state.juliaTourRunning = m_juliaController && m_juliaController->IsTraveling();
        state.colorCycling = m_paletteController && m_paletteController->IsAnimationRunning();
        state.zoomAnimating = m_zoomController && m_zoomController->IsAnimating();
        state.audioActive = m_audioController && m_audioController->IsActive();

        auto tintTabIcon = [this](FontIcon const& icon, bool active, wchar_t const* brushKey)
        {
            if (!icon) return;
            if (active)
            {
                if (auto brush = ResolveThemeBrush(brushKey))
                {
                    icon.Foreground(brush);
                    return;
                }
            }
            icon.ClearValue(IconElement::ForegroundProperty());
        };

        tintTabIcon(ExploreTabIcon(), state.ExploreActive(), state.juliaTourRunning ? L"PlayActionForegroundBrush" : L"HudZoomForegroundBrush");
        tintTabIcon(ColorTabIcon(), state.ColorActive(), L"PlayActionForegroundBrush");
        tintTabIcon(MotionTabIcon(), state.MotionActive(), L"PlayActionForegroundBrush");
        tintTabIcon(AudioTabIcon(), state.AudioActive(), L"PlayActionForegroundBrush");

        if (ActiveZoomPillText() && state.zoomAnimating && m_zoomController)
        {
            std::wstring label = m_zoomController->IsZoomInDirection() ? L"Zooming In " : L"Zooming Out ";
            label += std::wstring(FormatFloat(m_zoomController->ZoomSpeed(), 1));
            label += L"x";
            ActiveZoomPillText().Text(label);
        }

        if (ActiveZoomPill()) ActiveZoomPill().Visibility(state.zoomAnimating ? Visibility::Visible : Visibility::Collapsed);
        if (ActiveAudioPill()) ActiveAudioPill().Visibility(state.audioActive ? Visibility::Visible : Visibility::Collapsed);
        if (ActiveColorCyclePill()) ActiveColorCyclePill().Visibility(state.colorCycling ? Visibility::Visible : Visibility::Collapsed);
        if (ActiveJuliaTourPill()) ActiveJuliaTourPill().Visibility(state.juliaTourRunning ? Visibility::Visible : Visibility::Collapsed);
        if (ActiveModesStrip()) ActiveModesStrip().Visibility(state.AnyLiveActivity() ? Visibility::Visible : Visibility::Collapsed);
    }

    void MainWindow::ApplyBookmark(const Fractal::BookmarkLocation& bookmark, bool selectComboIndex, int comboIndex)
    {
        m_config.SetCenter(bookmark.centerX, bookmark.centerY);
        m_config.zoom = bookmark.zoom;
        m_baseIterations = bookmark.maxIterations;
        m_config.maxIterations = bookmark.maxIterations;

        ScopedEventSuppress suppress(m_suppressEventDepth);
        SyncMaxIterationsUi(bookmark.maxIterations);
        if (selectComboIndex) BookmarksComboBox().SelectedIndex(comboIndex);
    }

    void MainWindow::CopyTextToClipboard(
        std::wstring const& text,
        TextBlock const& statusTarget,
        wchar_t const* successMessage)
    {
        try
        {
            auto package = winrt::Windows::ApplicationModel::DataTransfer::DataPackage();
            package.SetText(text);
            winrt::Windows::ApplicationModel::DataTransfer::Clipboard::SetContent(package);
            statusTarget.Text(successMessage);
        }
        catch (const winrt::hresult_error&)
        {
            statusTarget.Text(L"Could not access clipboard. Please try again.");
        }
    }

    MainWindow::MainWindow()
    {
        m_paletteController = std::make_unique<PaletteEditorController>(*this);
        m_zoomController = std::make_unique<ZoomAnimationController>(*this);
        m_juliaController = std::make_unique<JuliaCompanionController>(*this);
        m_exportController = std::make_unique<ExportDialogController>(*this);
        m_libraryController = std::make_unique<UserLibraryController>(*this);
        m_audioController = std::make_unique<AudioVisualizerController>(*this);

        {
            ScopedEventSuppress suppress(m_suppressEventDepth);
            InitializeComponent();
        }
        Title(L"Fractal Studio - Mandelbrot Set");

        if (auto native = try_as<IWindowNative>())
        {
            HWND hwnd = nullptr;
            if (SUCCEEDED(native->get_WindowHandle(&hwnd)) && hwnd)
            {
                m_hwnd = hwnd;
                const UINT dpi = GetDpiForWindow(hwnd);
                if (dpi > 0)
                {
                    m_rasterScale = Fractal::SanitizeRasterizationScale(static_cast<double>(dpi) / 96.0);
                }
                const HINSTANCE instance = GetModuleHandleW(nullptr);
                const int bigW = dpi ? GetSystemMetricsForDpi(SM_CXICON, dpi) : GetSystemMetrics(SM_CXICON);
                const int bigH = dpi ? GetSystemMetricsForDpi(SM_CYICON, dpi) : GetSystemMetrics(SM_CYICON);
                const int smallW = dpi ? GetSystemMetricsForDpi(SM_CXSMICON, dpi) : GetSystemMetrics(SM_CXSMICON);
                const int smallH = dpi ? GetSystemMetricsForDpi(SM_CYSMICON, dpi) : GetSystemMetrics(SM_CYSMICON);
                if (auto hBig = static_cast<HICON>(LoadImageW(
                    instance, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON, bigW, bigH, LR_SHARED)))
                {
                    SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hBig));
                }
                if (auto hSmall = static_cast<HICON>(LoadImageW(
                    instance, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON, smallW, smallH, LR_SHARED)))
                {
                    SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hSmall));
                }
            }
        }

        auto weak = get_weak();
        auto dispatcher = DispatcherQueue();
        try
        {
            m_uiSettings = winrt::Windows::UI::ViewManagement::UISettings();
            m_accessibilitySettings = winrt::Windows::UI::ViewManagement::AccessibilitySettings();
            auto refreshSystemTheme = [weak, dispatcher]
            {
                dispatcher.TryEnqueue([weak]
                {
                    if (auto self = weak.get(); self && !self->m_isClosed)
                    {
                        self->ApplyAppTheme(self->m_appTheme);
                    }
                });
            };
            m_colorValuesChangedRevoker = m_uiSettings.ColorValuesChanged(
                winrt::auto_revoke, [refreshSystemTheme](auto&&, auto&&) { refreshSystemTheme(); });
            m_highContrastChangedRevoker = m_accessibilitySettings.HighContrastChanged(
                winrt::auto_revoke, [refreshSystemTheme](auto&&, auto&&) { refreshSystemTheme(); });
        }
        catch (const winrt::hresult_error&)
        {
        }

        WindowRoot().ActualThemeChanged([weak](auto&&, auto&&)
        {
            if (auto self = weak.get(); self && !self->m_isClosed)
            {
                self->SyncWindowThemeVisuals();
            }
        });
        WindowRoot().Loaded([weak](auto&&, auto&&)
        {
            if (auto self = weak.get(); self && !self->m_isClosed)
            {
                if (auto xamlRoot = self->WindowRoot().XamlRoot())
                {
                    self->m_xamlRootChangedRevoker = xamlRoot.Changed(
                        winrt::auto_revoke,
                        [weak](auto&&, auto&&)
                        {
                            if (auto win = weak.get(); win && !win->m_isClosed)
                            {
                                win->OnRasterizationScaleChanged();
                            }
                        });
                    self->OnRasterizationScaleChanged();
                }
                self->SyncWindowThemeVisuals();
            }
        });

        m_renderer = CreateBackgroundRenderer([](MainWindow& w) { w.OnRenderCompleted(); });
        InitializeControls();
        Closed([weak](auto&&, auto&&)
        {
            auto self = weak.get();
            if (!self) return;
            self->m_isClosed = true;
            self->m_colorValuesChangedRevoker.revoke();
            self->m_highContrastChangedRevoker.revoke();
            self->m_xamlRootChangedRevoker.revoke();
            if (self->m_audioController) self->m_audioController->Shutdown();
            if (self->m_libraryController) self->m_libraryController->Shutdown();
            if (self->m_exportController) self->m_exportController->Shutdown();
            if (self->m_juliaController) self->m_juliaController->Shutdown();
            if (self->m_zoomController) self->m_zoomController->Shutdown();
            if (self->m_paletteController) self->m_paletteController->Shutdown();
            self->m_mainDrag.Reset();
            if (self->m_renderer) self->m_renderer->Stop();
        });
    }

    MainWindow::~MainWindow()
    {
        m_colorValuesChangedRevoker.revoke();
        m_highContrastChangedRevoker.revoke();
        m_xamlRootChangedRevoker.revoke();
        if (m_audioController) m_audioController->Shutdown();
        if (m_libraryController) m_libraryController->Shutdown();
        if (m_exportController) m_exportController->Shutdown();
        if (m_juliaController) m_juliaController->Shutdown();
        if (m_zoomController) m_zoomController->Shutdown();
        if (m_paletteController) m_paletteController->Shutdown();
        if (m_renderer) m_renderer->Stop();
    }

    void MainWindow::InitializeControls()
    {
        {
            ScopedEventSuppress suppress(m_suppressEventDepth);

            // Load persisted user bookmarks and palettes before populating selectors
            m_libraryController->Initialize();

            // Populate Fractal Formulas
            for (const auto& type : Fractal::GetAllFractalTypes())
            {
                FractalTypeComboBox().Items().Append(box_value(Fractal::GetFractalTypeName(type)));
            }
            FractalTypeComboBox().SelectedIndex(0);

            // Populate Landmark Bookmarks
            PopulateBookmarks();

            // Populate Exterior & Interior Coloring Styles
            for (const auto mode : Fractal::GetAllColoringModes())
            {
                ColoringModeComboBox().Items().Append(box_value(Fractal::GetColoringModeName(mode)));
            }
            ColoringModeComboBox().SelectedIndex(0);

            for (const auto mode : Fractal::GetAllInteriorColoringModes())
            {
                InteriorColoringComboBox().Items().Append(box_value(Fractal::GetInteriorColoringModeName(mode)));
            }
            InteriorColoringComboBox().SelectedIndex(0);

            m_paletteController->Initialize();
            m_audioController->Initialize();
            m_zoomController->SyncTargetInputsFromCenter();
            m_zoomController->SyncManualTargetVisibility();
            SyncMaxIterationsUi(m_config.maxIterations);
        }

        SelectInspectorTab(Fractal::InspectorTab::Explore, false);
        m_navHistory.Reset(CaptureNavigationSnapshot());
        UpdateNavigationHistoryButtons();
        ApplyAppTheme(m_appTheme);
    }

    void MainWindow::PopulateBookmarks()
    {
        if (m_libraryController)
        {
            m_libraryController->PopulateBookmarks(true);
        }
    }

    void MainWindow::OnViewportSizeChanged(IInspectable const&, SizeChangedEventArgs const& e)
    {
        if (e.NewSize().Width <= 0 || e.NewSize().Height <= 0) return;
        m_viewportDipWidth = e.NewSize().Width;
        m_viewportDipHeight = e.NewSize().Height;
        ApplyViewportClip(FractalSurface(), e.NewSize().Width, e.NewSize().Height);
        const double newScale = QueryRasterizationScale();
        const bool scaleChanged = std::abs(newScale - m_rasterScale) > 1e-4;
        m_rasterScale = newScale;
        UpdateMainViewportMetrics();
        if (scaleChanged && m_juliaController)
        {
            m_juliaController->UpdateViewportMetrics(m_rasterScale);
        }
    }

    void MainWindow::UpdateMainViewportMetrics()
    {
        if (m_viewportDipWidth <= 0.0 || m_viewportDipHeight <= 0.0) return;
        const int w = Fractal::DipToPhysicalPixels(m_viewportDipWidth, m_rasterScale, 64);
        const int h = Fractal::DipToPhysicalPixels(m_viewportDipHeight, m_rasterScale, 64);

        if (w == m_currentPixelWidth && h == m_currentPixelHeight && m_bitmap)
        {
            ApplyPresentationTransform();
            return;
        }

        m_zoomController->ClearStagedFrame();
        m_hasPresentation = false;
        JuliaPointMarker().Visibility(Visibility::Collapsed);
        FractalImage().CenterPoint(float3{ 0.0f, 0.0f, 0.0f });
        m_centerPointInitialized = true;
        FractalImage().Scale(float3{ 1.0f, 1.0f, 1.0f });
        FractalImage().Translation(float3{ 0.0f, 0.0f, 0.0f });
        const double dipW = Fractal::PhysicalToDip(w, m_rasterScale);
        const double dipH = Fractal::PhysicalToDip(h, m_rasterScale);
        FractalImage().Width(dipW);
        FractalImage().Height(dipH);
        m_imageElementDipWidth = dipW;
        m_imageElementDipHeight = dipH;
        m_currentPixelWidth = w;
        m_currentPixelHeight = h;
        m_config.width = w;
        m_config.height = h;

        RenderFractal();
    }

    void MainWindow::CancelMainRender()
    {
        if (m_renderer) m_renderer->Cancel();
    }

    void MainWindow::ResetMainDrag()
    {
        m_mainDrag.Reset();
        if (FractalSurface()) FractalSurface().ReleasePointerCaptures();
    }

    void MainWindow::RenderFractal(bool continueAnimation)
    {
        if (m_isClosed || m_exportController->IsBlockingExportActive() || !m_renderer ||
            m_currentPixelWidth <= 0 || m_currentPixelHeight <= 0)
        {
            return;
        }
        if (!continueAnimation)
        {
            m_zoomController->ClearStagedFrame();
            m_hasCurrentFrame = false;
            if (!m_zoomController->IsAnimating())
            {
                m_renderer->ClearReferenceAnchor();
            }
            HudTimingText().Text(L"Rendering...");
            m_juliaController->RefreshSettings();
        }
        if (m_zoomController->IsAnimating())
        {
            const auto renderConfig = Fractal::AnimationRenderConfig(m_config);
            m_renderer->Submit(renderConfig, !continueAnimation, m_paletteController->GetLiveColorRequest());
        }
        else
        {
            m_renderer->Submit(m_config, !continueAnimation);
        }
    }

    void MainWindow::UploadOrRecolorMainFrame(const Fractal::RenderResult& result)
    {
        m_displayedConfig = result.config;
        m_lastFractalTimeMs = result.elapsedMs;
        if (!m_bitmap ||
            m_bitmap.PixelWidth() != m_displayedConfig.width ||
            m_bitmap.PixelHeight() != m_displayedConfig.height)
        {
            m_bitmap = WriteableBitmap(m_displayedConfig.width, m_displayedConfig.height);
            FractalImage().Source(m_bitmap);
        }

        const auto colorStart = std::chrono::high_resolution_clock::now();
        if (result.hasColoredPixels && result.paletteVersion == m_paletteController->PaletteVersion())
        {
            UploadPixelsToWriteableBitmap(m_bitmap, m_displayedPixels);
            const auto colorEnd = std::chrono::high_resolution_clock::now();
            m_lastColorTimeMs = result.colorElapsedMs +
                std::chrono::duration<double, std::milli>(colorEnd - colorStart).count();
        }
        else
        {
            m_paletteController->RecolorBitmap(m_bitmap, m_displayedConfig, m_iterations, m_subpixelSamples);
            const auto colorEnd = std::chrono::high_resolution_clock::now();
            m_lastColorTimeMs = std::chrono::duration<double, std::milli>(colorEnd - colorStart).count();
        }
    }

    void MainWindow::CommitStagedMainFrame(
        const Fractal::RenderResult& result,
        std::vector<float>& iterations,
        std::vector<Fractal::SubpixelSamples>& samples,
        std::vector<uint32_t>& pixels)
    {
        m_iterations.swap(iterations);
        m_subpixelSamples.swap(samples);
        m_displayedPixels.swap(pixels);
        UploadOrRecolorMainFrame(result);
    }

    void MainWindow::OnRenderCompleted()
    {
        if (m_isClosed || !m_renderer) return;
        const bool preserveMotion = m_zoomController->IsAnimating() && m_hasCurrentFrame && m_hasPresentation;

        if (preserveMotion)
        {
            m_zoomController->TryStageCompletedFrame(*m_renderer);
            return;
        }

        auto result = m_renderer->TakeCompleted(
            m_iterations,
            {},
            &m_subpixelSamples,
            &m_displayedPixels);
        if (!result) return;
        if (result->error)
        {
            if (m_zoomController->IsAnimating()) m_zoomController->Stop(false);
            m_renderer->Cancel();
            HudTimingText().Text(L"Fractal rendering failed. Try another view or a lower iteration count.");
            return;
        }

        m_hasCurrentFrame = true;
        UploadOrRecolorMainFrame(*result);
        ApplyPresentationTransform();
        m_zoomController->MarkHudUpdatedNow();
        UpdateHud(m_lastFractalTimeMs, m_lastColorTimeMs);
    }

    Fractal::FractalConfig MainWindow::PresentationCamera() const
    {
        return m_hasPresentation ? m_presentedCamera : m_config;
    }

    void MainWindow::ApplyPresentationTransform()
    {
        if (!m_hasCurrentFrame || m_displayedConfig.width <= 0 || m_displayedConfig.height <= 0) return;
        if (!m_centerPointInitialized)
        {
            FractalImage().CenterPoint(float3{ 0.0f, 0.0f, 0.0f });
            m_centerPointInitialized = true;
        }
        const double dipW = Fractal::PhysicalToDip(m_displayedConfig.width, m_rasterScale);
        const double dipH = Fractal::PhysicalToDip(m_displayedConfig.height, m_rasterScale);
        if (std::abs(m_imageElementDipWidth - dipW) > 1e-4 || std::abs(m_imageElementDipHeight - dipH) > 1e-4)
        {
            m_imageElementDipWidth = dipW;
            m_imageElementDipHeight = dipH;
            FractalImage().Width(dipW);
            FractalImage().Height(dipH);
        }
        const auto targetView = m_zoomController->IsAnimating()
            ? m_config
            : Fractal::FrameViewport(m_displayedConfig, m_currentPixelWidth, m_currentPixelHeight);
        const auto t = Fractal::FrameToDipViewport(m_displayedConfig, targetView, m_rasterScale);
        const float scale = (std::isfinite(t.scale) && t.scale > 0.0) ? static_cast<float>(t.scale) : 1.0f;
        const float tx = std::isfinite(t.x) ? static_cast<float>(t.x) : 0.0f;
        const float ty = std::isfinite(t.y) ? static_cast<float>(t.y) : 0.0f;
        FractalImage().Scale(float3{ scale, scale, 1.0f });
        FractalImage().Translation(float3{ tx, ty, 0.0f });
        m_presentedCamera = targetView;
        m_hasPresentation = true;
        if (m_juliaController->IsVisible()) m_juliaController->UpdateMarker();
    }

    void MainWindow::UpdateHud(double fractalTimeMs, double colorTimeMs)
    {
        const auto config = PresentationCamera();
        std::wostringstream coords;
        if (config.zoom >= 1e6)
        {
            const std::wstring xStr = config.hpCenterX.ToWString(16);
            const std::wstring yStr = config.hpCenterY.ToWString(16);
            coords << L"Center: (" << xStr << L", " << yStr << L")";
        }
        else
        {
            coords << L"Center: (" << FormatCoordinate(config.CenterX()).c_str()
                   << L", " << FormatCoordinate(config.CenterY()).c_str() << L")";
        }
        HudCoordsText().Text(coords.str());

        std::wstring zoomLabel = L"Zoom: " + std::wstring(FormatZoom(config.zoom).c_str());
        if (config.zoom >= Fractal::FractalEngine::DeepZoomThreshold)
        {
            zoomLabel += L" [1024-bit Perturbation]";
        }
        if (m_zoomController->IsAnimating())
        {
            if (m_zoomController->IsZoomInDirection() && m_zoomController->IsAutoPickTarget())
            {
                zoomLabel += L" [Auto-Exploring]";
            }
            else
            {
                zoomLabel += m_zoomController->IsZoomInDirection() ? L" [Zooming In]" : L" [Zooming Out]";
            }
        }
        HudZoomText().Text(zoomLabel);

        std::wostringstream timing;
        timing << L"Fractal: " << std::fixed << std::setprecision(1) << fractalTimeMs
               << L" ms | Color: " << std::fixed << std::setprecision(1) << colorTimeMs
               << L" ms | Iter: " << m_displayedConfig.maxIterations;
        HudTimingText().Text(timing.str());
    }

    void MainWindow::SyncFractalTypeChrome(Fractal::FractalType type)
    {
        const auto& desc = Fractal::GetFractalDescriptor(type);
        const auto& types = Fractal::GetAllFractalTypes();
        {
            ScopedEventSuppress suppress(m_suppressEventDepth);
            if (FractalTypeComboBox())
            {
                for (size_t i = 0; i < types.size(); ++i)
                {
                    if (types[i] == type)
                    {
                        if (FractalTypeComboBox().SelectedIndex() != static_cast<int>(i))
                        {
                            FractalTypeComboBox().SelectedIndex(static_cast<int>(i));
                        }
                        break;
                    }
                }
            }
        }

        if (JuliaOptionsPanel())
        {
            JuliaOptionsPanel().Visibility(desc.supportsJulia ? Visibility::Visible : Visibility::Collapsed);
        }

        if (ColoringModeComboBox())
        {
            const bool supportsOrbitColoring = desc.supportsOrbitColoring;
            ColoringModeComboBox().IsEnabled(supportsOrbitColoring);
            ColoringModeComboBox().Header(box_value(
                supportsOrbitColoring ? L"Exterior Coloring Style" : L"Exterior Coloring Style (N/A for Newton)"));
        }

        if (InteriorColoringComboBox())
        {
            const bool supportsOrbitColoring = desc.supportsOrbitColoring;
            InteriorColoringComboBox().IsEnabled(supportsOrbitColoring);
            InteriorColoringComboBox().Header(box_value(
                supportsOrbitColoring ? L"Interior Coloring Style" : L"Interior Coloring Style (N/A for Newton)"));
        }

        const auto typeName = Fractal::GetFractalTypeName(type);
        if (HudTitleText()) HudTitleText().Text(winrt::hstring(typeName));
        Title(winrt::hstring(L"Fractal Studio - " + typeName));

        PopulateBookmarks();
    }

    void MainWindow::ApplyImportedViewState(
        const Fractal::ViewState& state,
        bool loadedIterations,
        wchar_t const* successMessage,
        bool applyPalette)
    {
        if (m_isClosed || (m_exportController && m_exportController->IsBlockingExportActive())) return;

        {
            m_isRestoringNavigation = true;
            auto restoreGuard = MakeScopeExit([this]()
            {
                m_isRestoringNavigation = false;
            });

            if (m_zoomController && m_zoomController->IsAnimating())
            {
                m_zoomController->Stop(false);
            }
            if (m_juliaController)
            {
                m_juliaController->StopTravel(false);
            }
            CancelMainRender();
            if (m_juliaController) m_juliaController->CancelRender();
            ResetMainDrag();

            if (applyPalette)
            {
                m_paletteController->ApplySettings(state.palette, false);
            }

            const auto targetType = state.config.fractalType;
            const bool typeChanged = (m_config.fractalType != targetType);
            m_config.fractalType = targetType;
            m_config.smooth = state.config.smooth;
            m_config.coloringMode = state.config.coloringMode;
            m_config.interiorColoringMode = state.config.interiorColoringMode;
            m_config.renderStride = 1;
            m_config.edgeRefine = true;
            m_config.juliaSet = false;

            SyncFractalTypeChrome(targetType);

            {
                ScopedEventSuppress suppress(m_suppressEventDepth);
                if (SmoothToggle()) SmoothToggle().IsOn(m_config.smooth);
                if (ColoringModeComboBox())
                {
                    const auto modes = Fractal::GetAllColoringModes();
                    for (size_t i = 0; i < modes.size(); ++i)
                    {
                        if (modes[i] == m_config.coloringMode)
                        {
                            ColoringModeComboBox().SelectedIndex(static_cast<int>(i));
                            break;
                        }
                    }
                }
                if (InteriorColoringComboBox())
                {
                    const auto interiorModes = Fractal::GetAllInteriorColoringModes();
                    for (size_t i = 0; i < interiorModes.size(); ++i)
                    {
                        if (interiorModes[i] == m_config.interiorColoringMode)
                        {
                            InteriorColoringComboBox().SelectedIndex(static_cast<int>(i));
                            break;
                        }
                    }
                }
                if (BookmarksComboBox()) BookmarksComboBox().SelectedIndex(-1);
            }

            if (loadedIterations)
            {
                m_autoScaleIterations = false;
                m_baseIterations = std::clamp(state.config.maxIterations, 1, 100000000);
                m_config.maxIterations = m_baseIterations;
                {
                    ScopedEventSuppress suppress(m_suppressEventDepth);
                    if (AutoIterationsToggle()) AutoIterationsToggle().IsOn(false);
                }
                SyncMaxIterationsUi(m_config.maxIterations);
            }

            if (state.config.juliaSet && Fractal::SupportsJuliaCompanion(targetType))
            {
                if (typeChanged)
                {
                    const auto& bookmarks = Fractal::GetBookmarks(targetType);
                    if (!bookmarks.empty())
                    {
                        m_config.SetCenter(bookmarks[0].centerX, bookmarks[0].centerY);
                        m_config.zoom = bookmarks[0].zoom;
                    }
                    else
                    {
                        m_config.SetCenter(-0.75, 0.0);
                        m_config.zoom = 1.0;
                    }
                }
                if (!loadedIterations && m_autoScaleIterations)
                {
                    const int recommended = Fractal::FractalEngine::RecommendMaxIterations(
                        m_config.zoom, m_config.fractalType, m_baseIterations);
                    m_config.maxIterations = recommended;
                    SyncMaxIterationsUi(recommended);
                }
                if (m_juliaController)
                {
                    m_juliaController->RestoreState(
                        true,
                        targetType,
                        state.config.juliaX,
                        state.config.juliaY,
                        state.config.hpCenterX,
                        state.config.hpCenterY,
                        state.config.zoom);
                }
            }
            else
            {
                m_config.SetCenter(state.config.hpCenterX, state.config.hpCenterY);
                m_config.zoom = std::isfinite(state.config.zoom)
                    ? std::clamp(state.config.zoom, Fractal::MinZoom, Fractal::MaxZoom)
                    : 1.0;
                if (!loadedIterations && m_autoScaleIterations)
                {
                    const int recommended = Fractal::FractalEngine::RecommendMaxIterations(
                        m_config.zoom, m_config.fractalType, m_baseIterations);
                    m_config.maxIterations = recommended;
                    SyncMaxIterationsUi(recommended);
                }
                if (m_juliaController)
                {
                    if (!Fractal::SupportsJuliaCompanion(targetType))
                    {
                        m_juliaController->RestoreState(
                            false,
                            targetType,
                            Fractal::BigFloat(-0.75),
                            Fractal::BigFloat(0.0),
                            Fractal::BigFloat(0.0),
                            Fractal::BigFloat(0.0),
                            1.0);
                    }
                    else if (m_juliaController->IsVisible())
                    {
                        m_juliaController->UpdateLayout();
                        if (typeChanged)
                        {
                            m_juliaController->SelectParameter(m_config.hpCenterX, m_config.hpCenterY, false);
                        }
                        else
                        {
                            m_juliaController->RefreshSettings();
                            m_juliaController->RecolorIfVisible();
                            m_juliaController->UpdateMarker();
                        }
                    }
                }
            }

            if (m_zoomController)
            {
                m_zoomController->SyncTargetInputsFromCenter();
            }
        }

        RecordNavigationPoint(Fractal::NavigationCommitKind::Discrete);
        RenderFractal();
        if (successMessage && *successMessage)
        {
            if (state.config.juliaSet && m_juliaController && m_juliaController->IsVisible() && JuliaTimingText())
            {
                JuliaTimingText().Text(successMessage);
            }
            else if (HudTimingText())
            {
                HudTimingText().Text(successMessage);
            }
        }
    }

    void MainWindow::OnFractalTypeSelectionChanged(IInspectable const&, SelectionChangedEventArgs const&)
    {
        if (IsSuppressingEvents()) return;

        if (m_zoomController->IsAnimating())
        {
            m_zoomController->Stop(false);
        }

        const int index = FractalTypeComboBox().SelectedIndex();
        const auto& types = Fractal::GetAllFractalTypes();
        if (index >= 0 && index < static_cast<int>(types.size()))
        {
            const auto type = types[static_cast<size_t>(index)];
            m_config.fractalType = type;
            const auto& desc = Fractal::GetFractalDescriptor(type);
            const bool supportsJulia = desc.supportsJulia;

            SyncFractalTypeChrome(type);

            const auto& bookmarks = Fractal::GetBookmarks(type);
            if (!bookmarks.empty())
            {
                ApplyBookmark(bookmarks[0]);
            }

            if (!supportsJulia)
            {
                m_juliaController->RestoreState(
                    false,
                    type,
                    Fractal::BigFloat(-0.75),
                    Fractal::BigFloat(0.0),
                    Fractal::BigFloat(0.0),
                    Fractal::BigFloat(0.0),
                    1.0);
            }
            else
            {
                m_juliaController->UpdateLayout();
                if (m_juliaController->IsVisible())
                {
                    m_juliaController->SelectParameter(m_config.hpCenterX, m_config.hpCenterY, false);
                }
            }

            m_zoomController->SyncTargetInputsFromCenter();
            RecordNavigationPoint(Fractal::NavigationCommitKind::Discrete);
            RenderFractal();
        }
    }

    void MainWindow::ApplyBuiltInBookmarkSelection(const Fractal::BookmarkLocation& bookmark)
    {
        if (m_zoomController->IsAnimating())
        {
            m_zoomController->Stop(false);
        }

        ApplyBookmark(bookmark);
        m_zoomController->SyncTargetInputsFromCenter();
        RecordNavigationPoint(Fractal::NavigationCommitKind::Discrete);
        RenderFractal();
    }

    void MainWindow::OnBookmarkSelectionChanged(IInspectable const&, SelectionChangedEventArgs const&)
    {
        if (m_libraryController) m_libraryController->OnBookmarkSelectionChanged();
    }

    void MainWindow::OnIterationsSliderChanged(IInspectable const&, Primitives::RangeBaseValueChangedEventArgs const& e)
    {
        const int iter = static_cast<int>(std::lround(e.NewValue()));
        if (IterationsValueText())
        {
            IterationsValueText().Text(winrt::to_hstring(iter));
        }

        if (IsSuppressingEvents()) return;
        if (QualityExpander())
        {
            QualityExpander().Header(box_value(
                Fractal::FormatIterationsSummaryHeader(iter, m_autoScaleIterations)));
        }
        m_baseIterations = iter;
        m_config.maxIterations = iter;
        RenderFractal();
    }

    void MainWindow::OnAutoIterationsToggleChanged(IInspectable const&, RoutedEventArgs const&)
    {
        if (IsSuppressingEvents() || !AutoIterationsToggle() || !IterationsSlider() || !IterationsValueText()) return;
        m_autoScaleIterations = AutoIterationsToggle().IsOn();
        if (m_autoScaleIterations)
        {
            const int recommended = Fractal::FractalEngine::RecommendMaxIterations(
                m_config.zoom, m_config.fractalType, m_baseIterations);
            m_config.maxIterations = recommended;
            SyncMaxIterationsUi(recommended);
            RenderFractal();
        }
        else if (QualityExpander())
        {
            QualityExpander().Header(box_value(
                Fractal::FormatIterationsSummaryHeader(m_config.maxIterations, false)));
        }
        m_juliaController->RefreshSettings();
    }

    void MainWindow::OnSmoothToggleChanged(IInspectable const&, RoutedEventArgs const&)
    {
        if (IsSuppressingEvents() || !SmoothToggle()) return;
        m_config.smooth = SmoothToggle().IsOn();
        RenderFractal();
        m_juliaController->RefreshSettings();
    }

    void MainWindow::OnColoringModeSelectionChanged(IInspectable const&, SelectionChangedEventArgs const&)
    {
        if (IsSuppressingEvents() || !ColoringModeComboBox()) return;
        const int index = ColoringModeComboBox().SelectedIndex();
        const auto modes = Fractal::GetAllColoringModes();
        if (index < 0 || index >= static_cast<int>(modes.size())) return;
        if (m_config.coloringMode == modes[static_cast<size_t>(index)]) return;
        m_config.coloringMode = modes[static_cast<size_t>(index)];
        if (!Fractal::GetFractalDescriptor(m_config.fractalType).supportsOrbitColoring) return;
        RenderFractal();
        m_juliaController->RefreshSettings();
    }

    void MainWindow::OnInteriorColoringSelectionChanged(IInspectable const&, SelectionChangedEventArgs const&)
    {
        if (IsSuppressingEvents() || !InteriorColoringComboBox()) return;
        const int index = InteriorColoringComboBox().SelectedIndex();
        const auto modes = Fractal::GetAllInteriorColoringModes();
        if (index < 0 || index >= static_cast<int>(modes.size())) return;
        if (m_config.interiorColoringMode == modes[static_cast<size_t>(index)]) return;
        m_config.interiorColoringMode = modes[static_cast<size_t>(index)];
        if (!Fractal::GetFractalDescriptor(m_config.fractalType).supportsOrbitColoring) return;
        RenderFractal();
        m_juliaController->RefreshSettings();
    }

    // Thin XAML event forwarders to controllers

    void MainWindow::OnJuliaViewToggled(IInspectable const&, RoutedEventArgs const&) { m_juliaController->OnViewToggled(); }
    void MainWindow::OnJuliaUseCenterClick(IInspectable const&, RoutedEventArgs const&) { m_juliaController->OnUseCenterClick(); }
    void MainWindow::OnJuliaCloseClick(IInspectable const&, RoutedEventArgs const&) { m_juliaController->OnCloseClick(); }
    void MainWindow::OnJuliaTravelClick(IInspectable const&, RoutedEventArgs const&) { m_juliaController->OnTravelClick(); }
    void MainWindow::OnJuliaTravelSpeedChanged(IInspectable const&, Primitives::RangeBaseValueChangedEventArgs const& e) { m_juliaController->OnTravelSpeedChanged(e.NewValue()); }
    void MainWindow::OnViewportLayoutSizeChanged(IInspectable const&, SizeChangedEventArgs const&) { m_juliaController->OnViewportLayoutSizeChanged(); }
    void MainWindow::OnJuliaViewportSizeChanged(IInspectable const&, SizeChangedEventArgs const& e)
    {
        if (m_isClosed) return;
        const double newScale = QueryRasterizationScale();
        if (std::abs(newScale - m_rasterScale) > 1e-4)
        {
            m_rasterScale = newScale;
            UpdateMainViewportMetrics();
        }
        m_juliaController->OnViewportSizeChanged(e.NewSize().Width, e.NewSize().Height);
    }
    void MainWindow::OnJuliaPointerPressed(IInspectable const&, Input::PointerRoutedEventArgs const& e) { m_juliaController->OnPointerPressed(e); }
    void MainWindow::OnJuliaPointerMoved(IInspectable const&, Input::PointerRoutedEventArgs const& e) { m_juliaController->OnPointerMoved(e); }
    void MainWindow::OnJuliaPointerReleased(IInspectable const&, Input::PointerRoutedEventArgs const& e) { m_juliaController->OnPointerReleased(e); }
    void MainWindow::OnJuliaPointerWheelChanged(IInspectable const&, Input::PointerRoutedEventArgs const& e) { m_juliaController->OnPointerWheelChanged(e); }
    void MainWindow::OnJuliaDoubleTapped(IInspectable const&, Input::DoubleTappedRoutedEventArgs const& e) { m_juliaController->OnDoubleTapped(e); }
    void MainWindow::OnJuliaZoomInClick(IInspectable const&, RoutedEventArgs const&) { m_juliaController->OnZoomInClick(); }
    void MainWindow::OnJuliaZoomOutClick(IInspectable const&, RoutedEventArgs const&) { m_juliaController->OnZoomOutClick(); }
    void MainWindow::OnJuliaResetClick(IInspectable const&, RoutedEventArgs const&) { m_juliaController->OnResetClick(); }
    winrt::Windows::Foundation::IAsyncAction MainWindow::OnJuliaExportClick(IInspectable const&, RoutedEventArgs const&) { return m_exportController->ExportViewportAsync(true); }
    void MainWindow::OnJuliaCopyCoordsClick(IInspectable const&, RoutedEventArgs const&) { m_juliaController->OnCopyCoordsClick(); }

    void MainWindow::OnThemeSystemClick(IInspectable const&, RoutedEventArgs const&) { ApplyAppTheme(Fractal::AppTheme::System); }
    void MainWindow::OnThemeLightClick(IInspectable const&, RoutedEventArgs const&) { ApplyAppTheme(Fractal::AppTheme::Light); }
    void MainWindow::OnThemeDarkClick(IInspectable const&, RoutedEventArgs const&) { ApplyAppTheme(Fractal::AppTheme::Dark); }

    void MainWindow::OnInspectorTabSelectionChanged(SelectorBar const& sender, SelectorBarSelectionChangedEventArgs const&)
    {
        if (IsSuppressingEvents() || m_isClosed || !sender) return;
        const auto selected = sender.SelectedItem();
        if (!selected) return;
        if (selected == ColorTabItem()) SelectInspectorTab(Fractal::InspectorTab::Color, false);
        else if (selected == MotionTabItem()) SelectInspectorTab(Fractal::InspectorTab::Motion, false);
        else if (selected == AudioTabItem()) SelectInspectorTab(Fractal::InspectorTab::Audio, false);
        else SelectInspectorTab(Fractal::InspectorTab::Explore, false);
    }

    void MainWindow::OnActiveZoomPillClick(IInspectable const&, RoutedEventArgs const&) { SelectInspectorTab(Fractal::InspectorTab::Motion, true); }
    void MainWindow::OnActiveZoomStopClick(IInspectable const&, RoutedEventArgs const&) { if (m_zoomController) m_zoomController->Stop(); }
    void MainWindow::OnActiveAudioPillClick(IInspectable const&, RoutedEventArgs const&) { SelectInspectorTab(Fractal::InspectorTab::Audio, true); }
    void MainWindow::OnActiveAudioStopClick(IInspectable const&, RoutedEventArgs const&) { if (m_audioController && m_audioController->IsActive()) m_audioController->Toggle(); }
    void MainWindow::OnActiveColorCyclePillClick(IInspectable const&, RoutedEventArgs const&) { SelectInspectorTab(Fractal::InspectorTab::Color, true); }
    void MainWindow::OnActiveColorCycleStopClick(IInspectable const&, RoutedEventArgs const&) { if (m_paletteController) m_paletteController->StopAnimationAndUncheck(); }
    void MainWindow::OnActiveJuliaTourPillClick(IInspectable const&, RoutedEventArgs const&) { SelectInspectorTab(Fractal::InspectorTab::Explore, true); }
    void MainWindow::OnActiveJuliaTourStopClick(IInspectable const&, RoutedEventArgs const&) { if (m_juliaController) m_juliaController->StopTravel(); }

    void MainWindow::OnOverlayZoomToggleClick(IInspectable const&, RoutedEventArgs const&) { m_zoomController->Toggle(); }
    void MainWindow::OnOverlayAudioToggleClick(IInspectable const&, RoutedEventArgs const&) { m_audioController->Toggle(); }
    void MainWindow::OnUseCurrentCenterClick(IInspectable const&, RoutedEventArgs const&) { m_zoomController->SyncTargetInputsFromCenter(); }
    void MainWindow::OnRandomTargetToggleChanged(IInspectable const&, RoutedEventArgs const&) { m_zoomController->OnRandomTargetToggleChanged(); }
    void MainWindow::OnZoomDirectionInClick(IInspectable const&, RoutedEventArgs const&) { if (!IsSuppressingEvents()) m_zoomController->SetZoomDirection(true); }
    void MainWindow::OnZoomDirectionOutClick(IInspectable const&, RoutedEventArgs const&) { if (!IsSuppressingEvents()) m_zoomController->SetZoomDirection(false); }
    void MainWindow::OnZoomSpeedSliderChanged(IInspectable const&, Primitives::RangeBaseValueChangedEventArgs const& e) { m_zoomController->OnZoomSpeedChanged(e.NewValue()); }
    void MainWindow::OnStartZoomClick(IInspectable const&, RoutedEventArgs const&) { if (!IsSuppressingEvents()) m_zoomController->Start(); }
    void MainWindow::OnStopZoomClick(IInspectable const&, RoutedEventArgs const&) { if (!IsSuppressingEvents()) m_zoomController->Stop(); }

    winrt::Windows::Foundation::IAsyncAction MainWindow::OnSaveBookmarkClick(IInspectable const&, RoutedEventArgs const&) { return m_libraryController->SaveCurrentBookmarkAsync(); }
    winrt::Windows::Foundation::IAsyncAction MainWindow::OnManageBookmarksClick(IInspectable const&, RoutedEventArgs const&) { return m_libraryController->ShowManageBookmarksDialogAsync(); }

    void MainWindow::OnThemePresetSelectionChanged(IInspectable const&, SelectionChangedEventArgs const&) { m_paletteController->OnThemePresetSelectionChanged(); }
    void MainWindow::OnGradientInterpolationSelectionChanged(IInspectable const&, SelectionChangedEventArgs const&) { m_paletteController->OnGradientInterpolationSelectionChanged(); }
    winrt::Windows::Foundation::IAsyncAction MainWindow::OnSavePaletteClick(IInspectable const&, RoutedEventArgs const&) { return m_libraryController->SaveCurrentPaletteAsync(); }
    winrt::Windows::Foundation::IAsyncAction MainWindow::OnManagePalettesClick(IInspectable const&, RoutedEventArgs const&) { return m_libraryController->ShowManagePalettesDialogAsync(); }
    void MainWindow::OnRandomizePaletteClick(IInspectable const&, RoutedEventArgs const&) { m_paletteController->OnRandomizePaletteClick(); }
    winrt::Windows::Foundation::IAsyncAction MainWindow::OnImportPaletteClick(IInspectable const&, RoutedEventArgs const&) { return m_libraryController->ImportExternalPaletteDialogAsync(); }
    void MainWindow::OnApplyCosinePresetClick(IInspectable const&, RoutedEventArgs const&) { m_paletteController->OnApplyCosinePresetClick(); }
    void MainWindow::OnFrequencySliderChanged(IInspectable const&, Primitives::RangeBaseValueChangedEventArgs const& e) { m_paletteController->OnFrequencySliderChanged(e.NewValue()); }
    void MainWindow::OnPhaseSliderChanged(IInspectable const&, Primitives::RangeBaseValueChangedEventArgs const& e) { m_paletteController->OnPhaseSliderChanged(e.NewValue()); }
    void MainWindow::OnAnimateToggleClick(IInspectable const&, RoutedEventArgs const&) { m_paletteController->OnAnimateToggleClick(); }
    void MainWindow::OnInvertChecked(IInspectable const&, RoutedEventArgs const&) { m_paletteController->OnInvertChanged(true); }
    void MainWindow::OnInvertUnchecked(IInspectable const&, RoutedEventArgs const&) { m_paletteController->OnInvertChanged(false); }
    void MainWindow::OnHistogramToggleChanged(IInspectable const&, RoutedEventArgs const&) { m_paletteController->OnHistogramToggleChanged(); }
    void MainWindow::OnLightingToggleChanged(IInspectable const&, RoutedEventArgs const&) { m_paletteController->OnLightingToggleChanged(); }
    void MainWindow::OnLightAzimuthSliderChanged(IInspectable const&, Primitives::RangeBaseValueChangedEventArgs const& e) { m_paletteController->OnLightAzimuthSliderChanged(e.NewValue()); }
    void MainWindow::OnLightElevationSliderChanged(IInspectable const&, Primitives::RangeBaseValueChangedEventArgs const& e) { m_paletteController->OnLightElevationSliderChanged(e.NewValue()); }
    void MainWindow::OnLightStrengthSliderChanged(IInspectable const&, Primitives::RangeBaseValueChangedEventArgs const& e) { m_paletteController->OnLightStrengthSliderChanged(e.NewValue()); }

    void MainWindow::OnAudioReactiveToggled(IInspectable const&, RoutedEventArgs const&) { m_audioController->OnToggleChanged(); }
    void MainWindow::OnAudioSourceSelectionChanged(IInspectable const&, SelectionChangedEventArgs const&) { m_audioController->OnSourceSelectionChanged(); }
    void MainWindow::OnAudioRefreshSourcesClick(IInspectable const&, RoutedEventArgs const&) { m_audioController->OnRefreshSourcesClick(); }
    void MainWindow::OnAudioPresetSelectionChanged(IInspectable const&, SelectionChangedEventArgs const&) { m_audioController->OnPresetSelectionChanged(); }
    void MainWindow::OnAudioSensitivitySliderChanged(IInspectable const&, Primitives::RangeBaseValueChangedEventArgs const& e) { m_audioController->OnSensitivitySliderChanged(e.NewValue()); }
    void MainWindow::OnAudioSmoothingSliderChanged(IInspectable const&, Primitives::RangeBaseValueChangedEventArgs const& e) { m_audioController->OnSmoothingSliderChanged(e.NewValue()); }
    void MainWindow::OnAudioTargetSliderChanged(IInspectable const&, Primitives::RangeBaseValueChangedEventArgs const&) { m_audioController->OnTargetSliderChanged(); }
    void MainWindow::OnViewportSpectrumToggled(IInspectable const&, RoutedEventArgs const&) { m_audioController->OnViewportSpectrumToggled(); }

    void MainWindow::OnStopSelectionChanged(IInspectable const&, SelectionChangedEventArgs const&) { m_paletteController->OnStopSelectionChanged(); }
    void MainWindow::OnAddStopClick(IInspectable const&, RoutedEventArgs const&) { m_paletteController->OnAddStopClick(); }
    void MainWindow::OnRemoveStopClick(IInspectable const&, RoutedEventArgs const&) { m_paletteController->OnRemoveStopClick(); }
    void MainWindow::OnStopPositionSliderChanged(IInspectable const&, Primitives::RangeBaseValueChangedEventArgs const& e) { m_paletteController->OnStopPositionSliderChanged(e.NewValue()); }
    void MainWindow::OnStopColorChanged(IInspectable const&, Primitives::RangeBaseValueChangedEventArgs const&) { m_paletteController->OnStopColorChanged(); }

    winrt::Windows::Foundation::IAsyncAction MainWindow::OnExportMovieClick(IInspectable const&, RoutedEventArgs const&) { return m_exportController->ExportMovieAsync(); }
    void MainWindow::OnMovieCancelClick(IInspectable const&, RoutedEventArgs const&) { m_exportController->OnCancelOverlayClick(); }
    winrt::Windows::Foundation::IAsyncAction MainWindow::OnExportImageClick(IInspectable const&, RoutedEventArgs const&) { return m_exportController->ExportViewportAsync(false); }
    void MainWindow::OnCopyCoordsClick(IInspectable const&, RoutedEventArgs const&) { m_exportController->CopyMainCoordinates(); }
    winrt::Windows::Foundation::IAsyncAction MainWindow::OnPasteConfigClick(IInspectable const&, RoutedEventArgs const&) { return m_exportController->PasteConfigFromClipboardAsync(); }
    winrt::Windows::Foundation::IAsyncAction MainWindow::OnImportConfigClick(IInspectable const&, RoutedEventArgs const&) { return m_exportController->ImportConfigFromFileDialogAsync(); }
    void MainWindow::OnWindowDrop(IInspectable const&, DragEventArgs const& e) { m_exportController->HandleWindowDropAsync(e); }
}
