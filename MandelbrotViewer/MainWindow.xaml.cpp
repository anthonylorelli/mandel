#include "pch.h"
#include "MainWindow.xaml.h"
#include "ViewState.h"
#include "FramePresentation.h"
#include "JuliaView.h"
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
using namespace winrt::Windows::Storage::Streams;
using namespace winrt::Windows::Foundation::Numerics;

namespace winrt::MandelbrotViewer::implementation
{
    winrt::hstring MainWindow::FormatFloat(double val, int precision)
    {
        std::wostringstream ss;
        ss << std::fixed << std::setprecision(precision) << val;
        return winrt::hstring(ss.str());
    }

    static winrt::hstring FormatCoordinate(double val)
    {
        std::wostringstream ss;
        ss << (val >= 0.0 ? L"+" : L"") << std::fixed << std::setprecision(8) << val;
        return winrt::hstring(ss.str());
    }

    winrt::hstring MainWindow::FormatZoom(double zoom)
    {
        std::wostringstream ss;
        if (zoom < 1e4)
        {
            ss << std::fixed << std::setprecision(1) << zoom << L"x";
        }
        else
        {
            ss << std::scientific << std::setprecision(2) << zoom << L"x";
        }
        return winrt::hstring(ss.str());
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
            const bool dark = IsEffectiveDarkTheme();
            icon.Glyph(running ? L"\uE71A" : L"\uE768");
            const winrt::Windows::UI::Color color = running
                ? (dark ? winrt::Windows::UI::Color{ 255, 255, 107, 107 } : winrt::Windows::UI::Color{ 255, 197, 34, 31 })
                : (dark ? winrt::Windows::UI::Color{ 255, 81, 207, 102 } : winrt::Windows::UI::Color{ 255, 24, 128, 56 });
            icon.Foreground(Media::SolidColorBrush(color));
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
            return Mandelbrot::IsSystemBackgroundDark(bg.R, bg.G, bg.B);
        }
        return Application::Current().RequestedTheme() == ApplicationTheme::Dark;
    }

    bool MainWindow::IsEffectiveDarkTheme() const
    {
        return Mandelbrot::IsDarkAppTheme(m_appTheme, QuerySystemDarkTheme());
    }

    void MainWindow::ApplyAppTheme(Mandelbrot::AppTheme theme)
    {
        m_appTheme = theme;
        if (WindowRoot())
        {
            const bool highContrast = m_accessibilitySettings && m_accessibilitySettings.HighContrast();
            ElementTheme targetTheme = ElementTheme::Default;
            if (theme == Mandelbrot::AppTheme::Light)
            {
                targetTheme = ElementTheme::Light;
            }
            else if (theme == Mandelbrot::AppTheme::Dark)
            {
                targetTheme = ElementTheme::Dark;
            }
            else if (!highContrast)
            {
                const bool systemDark = QuerySystemDarkTheme();
                const bool appStartupDark = Application::Current().RequestedTheme() == ApplicationTheme::Dark;
                targetTheme = (systemDark == appStartupDark)
                    ? ElementTheme::Default
                    : (systemDark ? ElementTheme::Dark : ElementTheme::Light);
            }
            if (WindowRoot().RequestedTheme() != targetTheme)
            {
                WindowRoot().RequestedTheme(targetTheme);
            }
        }

        if (AppThemeComboBox())
        {
            const int desiredIndex = static_cast<int>(theme);
            if (AppThemeComboBox().SelectedIndex() != desiredIndex)
            {
                ScopedEventSuppress suppress(m_suppressEventDepth);
                AppThemeComboBox().SelectedIndex(desiredIndex);
            }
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

        if (ThemeCycleIcon() && ThemeCycleButton())
        {
            wchar_t const* glyph = L"\uE770";
            std::wstring tooltip = L"Appearance: ";
            tooltip += Mandelbrot::GetAppThemeName(m_appTheme);
            if (m_appTheme == Mandelbrot::AppTheme::System)
            {
                glyph = L"\uE770";
                tooltip += dark ? L" (Dark)" : L" (Light)";
            }
            else if (m_appTheme == Mandelbrot::AppTheme::Light)
            {
                glyph = L"\uE706";
            }
            else
            {
                glyph = L"\uE708";
            }
            tooltip += L" \u2014 Click to switch";
            ThemeCycleIcon().Glyph(glyph);
            ToolTipService::SetToolTip(ThemeCycleButton(), box_value(tooltip));
            Automation::AutomationProperties::SetName(ThemeCycleButton(), tooltip);
        }

        UpdatePlayStopVisual(
            OverlayPlayZoomIcon(), OverlayPlayZoomButton(), m_isZoomAnimating,
            L"Start Animated Zoom", L"Stop Animated Zoom");
        UpdatePlayStopVisual(
            JuliaTravelIcon(), JuliaTravelOverlayButton(), m_juliaTraveling,
            L"Start Random Julia Tour", L"Stop Random Julia Tour",
            L"Start random Julia tour", L"Stop random Julia tour");
    }

    std::unique_ptr<Mandelbrot::BackgroundRenderer> MainWindow::CreateBackgroundRenderer(void (MainWindow::*onCompleted)())
    {
        auto weak = get_weak();
        auto dispatcher = DispatcherQueue();
        return std::make_unique<Mandelbrot::BackgroundRenderer>([weak, dispatcher, onCompleted]
        {
            dispatcher.TryEnqueue([weak, onCompleted]
            {
                if (auto window = weak.get()) (window.get()->*onCompleted)();
            });
        }, Mandelbrot::BackgroundRenderer::Compute{}, Mandelbrot::ExecutionMode::Gpu);
    }

    void MainWindow::SyncMaxIterationsUi(int value, int sliderThreshold)
    {
        if (!IterationsSlider() || !IterationsValueText()) return;
        if (sliderThreshold > 0 && std::abs(static_cast<int>(IterationsSlider().Value()) - value) < sliderThreshold)
            return;
        ScopedEventSuppress suppress(m_suppressEventDepth);
        IterationsSlider().Value(value);
        IterationsValueText().Text(winrt::to_hstring(value));
    }

    void MainWindow::ApplyBookmark(const Mandelbrot::BookmarkLocation& bookmark, bool selectComboIndex, int comboIndex)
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
                        if (self->m_appTheme == Mandelbrot::AppTheme::System)
                        {
                            self->ApplyAppTheme(Mandelbrot::AppTheme::System);
                        }
                        else
                        {
                            self->SyncWindowThemeVisuals();
                        }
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
                self->SyncWindowThemeVisuals();
            }
        });

        m_renderer = CreateBackgroundRenderer(&MainWindow::OnRenderCompleted);
        InitializeControls();
        Closed([weak](auto&&, auto&&)
        {
            auto self = weak.get();
            if (!self) return;
            self->m_isClosed = true;
            self->m_colorValuesChangedRevoker.revoke();
            self->m_highContrastChangedRevoker.revoke();
            self->m_renderingRevoker.revoke();
            if (self->m_movieProgressTimer) self->m_movieProgressTimer.Stop();
            if (self->m_movieExporter) self->m_movieExporter->Stop();
            if (self->m_imageProgressTimer) self->m_imageProgressTimer.Stop();
            if (self->m_imageExporter) self->m_imageExporter->Stop();
            self->StopJuliaTravel(false);
            self->m_isZoomAnimating = false;
            self->m_isDragging = false;
            self->m_stagedFrame.hasFrame = false;
            if (self->m_animateTimer) self->m_animateTimer.Stop();
            if (self->m_renderer) self->m_renderer->Stop();
            if (self->m_juliaRenderer) self->m_juliaRenderer->Stop();
            // Signal warmup threads to stop and boost priority without blocking window teardown;
            // ~MainWindow() joins cleanly before process static destructors run.
            self->StopShaderWarmup(false);
        });
    }

    MainWindow::~MainWindow()
    {
        m_renderingRevoker.revoke();
        if (m_movieExporter) m_movieExporter->Stop();
        if (m_imageExporter) m_imageExporter->Stop();
        if (m_renderer) m_renderer->Stop();
        if (m_juliaRenderer) m_juliaRenderer->Stop();
        StopShaderWarmup(true);
    }

    void MainWindow::StartShaderWarmup()
    {
        if (m_shaderWarmupStarted || m_isClosed || !m_renderer || !m_renderer->IsGpuAvailable()) return;
        m_shaderWarmupStarted = true;
        m_shaderWarmupCancel.store(false, std::memory_order_relaxed);
        m_shaderWarmupThread = std::thread([cancel = &m_shaderWarmupCancel]()
        {
            Mandelbrot::MandelbrotEngine::PrecompileGpuShaders(cancel);
        });
    }

    void MainWindow::StopShaderWarmup(bool join)
    {
        m_shaderWarmupCancel.store(true, std::memory_order_relaxed);
        if (m_shaderWarmupThread.joinable())
        {
            SetThreadPriority(m_shaderWarmupThread.native_handle(), THREAD_PRIORITY_NORMAL);
            if (join)
            {
                m_shaderWarmupThread.join();
            }
        }
    }

    void MainWindow::InitializeControls()
    {
        {
            ScopedEventSuppress suppress(m_suppressEventDepth);

            // Initialize preview bitmap (256 x 1)
            m_previewBitmap = WriteableBitmap(256, 1);
            PalettePreviewImage().Source(m_previewBitmap);

            // Populate App Appearance Themes (System Default selected on launch)
            for (const auto theme : Mandelbrot::GetAllAppThemes())
            {
                AppThemeComboBox().Items().Append(box_value(Mandelbrot::GetAppThemeName(theme)));
            }
            AppThemeComboBox().SelectedIndex(static_cast<int>(m_appTheme));

            // Populate Fractal Formulas
            for (const auto& type : Mandelbrot::GetAllFractalTypes())
            {
                FractalTypeComboBox().Items().Append(box_value(Mandelbrot::GetFractalTypeName(type)));
            }
            FractalTypeComboBox().SelectedIndex(0);

            // Populate Landmark Bookmarks
            PopulateBookmarks();

            // Populate Theme Presets
            const auto& presets = Mandelbrot::GetAllPresets();
            for (const auto& preset : presets)
            {
                ThemePresetComboBox().Items().Append(box_value(Mandelbrot::GetPresetName(preset)));
            }
            ThemePresetComboBox().SelectedIndex(0);

            // Populate Orbit Coloring Styles
            for (const auto mode : Mandelbrot::GetAllColoringModes())
            {
                ColoringModeComboBox().Items().Append(box_value(Mandelbrot::GetColoringModeName(mode)));
            }
            ColoringModeComboBox().SelectedIndex(0);

            // Setup live animation timer
            auto weak = get_weak();
            m_animateTimer = DispatcherTimer();
            m_animateTimer.Interval(std::chrono::milliseconds(25));
            m_animateTimer.Tick([weak](auto&&, auto&&)
            {
                auto self = weak.get();
                if (!self || self->m_isClosed) return;
                self->m_phaseOffset = std::fmod(self->m_phaseOffset + 0.005f, 1.0f);

                if (self->m_isZoomAnimating)
                {
                    // Let off-thread GPU/worker live zoom renders carry continuous phase updates
                    // with full 4x AA instead of invalidating m_paletteVersion and stalling VSync.
                    self->m_cachedLiveColorRequest.reset();
                    if (self->m_juliaVisible)
                    {
                        self->RecolorBitmap(
                            self->m_juliaBitmap,
                            self->m_juliaDisplayedConfig,
                            self->m_juliaIterations,
                            self->m_juliaSamples);
                    }
                    return;
                }

                {
                    ScopedEventSuppress innerSuppress(self->m_suppressEventDepth);
                    self->PhaseSlider().Value(self->m_phaseOffset);
                    self->PhaseValueText().Text(FormatFloat(self->m_phaseOffset, 2));
                }

                self->RecolorBuffer();
            });

            // Populate custom gradient stops UI
            PopulateStopSelector();
            SyncTargetInputsFromCenter();
        }

        ApplyAppTheme(m_appTheme);
        UpdateGradientPreview();
    }

    void MainWindow::PopulateBookmarks()
    {
        ScopedEventSuppress suppress(m_suppressEventDepth);
        BookmarksComboBox().Items().Clear();
        const auto& bookmarks = Mandelbrot::GetBookmarks(m_config.fractalType);
        for (const auto& bm : bookmarks)
        {
            BookmarksComboBox().Items().Append(box_value(bm.name));
        }
        if (!bookmarks.empty())
        {
            BookmarksComboBox().SelectedIndex(0);
        }
    }

    void MainWindow::OnViewportSizeChanged(IInspectable const&, SizeChangedEventArgs const& e)
    {
        if (e.NewSize().Width <= 0 || e.NewSize().Height <= 0) return;
        const int w = std::max(64, static_cast<int>(std::ceil(e.NewSize().Width)));
        const int h = std::max(64, static_cast<int>(std::ceil(e.NewSize().Height)));
        auto clip = Media::RectangleGeometry();
        clip.Rect(winrt::Windows::Foundation::Rect{ 0.0f, 0.0f, e.NewSize().Width, e.NewSize().Height });
        FractalSurface().Clip(clip);

        if (w == m_currentPixelWidth && h == m_currentPixelHeight && m_bitmap)
        {
            return;
        }

        m_stagedFrame.hasFrame = false;
        m_hasPresentation = false;
        JuliaPointMarker().Visibility(Visibility::Collapsed);
        FractalImage().CenterPoint(float3{ 0.0f, 0.0f, 0.0f });
        m_centerPointInitialized = true;
        FractalImage().Scale(float3{ 1.0f, 1.0f, 1.0f });
        FractalImage().Translation(float3{ 0.0f, 0.0f, 0.0f });
        FractalImage().Width(w);
        FractalImage().Height(h);
        m_imageElementWidth = w;
        m_imageElementHeight = h;
        m_currentPixelWidth = w;
        m_currentPixelHeight = h;
        m_config.width = w;
        m_config.height = h;

        RenderFractal();
    }

    std::shared_ptr<const Mandelbrot::RenderColorRequest> MainWindow::GetLiveColorRequest()
    {
        if (!m_cachedLiveColorRequest || m_cachedLiveColorVersion != m_paletteVersion)
        {
            auto req = std::make_shared<Mandelbrot::RenderColorRequest>();
            req->palette.theme = m_theme;
            req->palette.frequency = m_frequency;
            req->palette.phaseOffset = m_phaseOffset;
            req->palette.invert = m_invertColors;
            req->palette.interiorColor = m_interiorColor;
            req->palette.lighting = m_lighting;
            req->palette.histogramEqualize = m_histogramEqualize;
            req->fastLiveSubpixels = true;
            req->paletteVersion = m_paletteVersion;
            m_cachedLiveColorRequest = std::move(req);
            m_cachedLiveColorVersion = m_paletteVersion;
        }
        return m_cachedLiveColorRequest;
    }

    void MainWindow::RenderFractal(bool continueAnimation)
    {
        if (m_isClosed || IsBlockingExportActive() || !m_renderer || m_currentPixelWidth <= 0 || m_currentPixelHeight <= 0) return;
        if (!continueAnimation)
        {
            m_stagedFrame.hasFrame = false;
            m_hasCurrentFrame = false;
            if (!m_isZoomAnimating)
            {
                m_renderer->ClearReferenceAnchor();
            }
            HudTimingText().Text(L"Rendering...");
            RefreshJuliaSettings();
        }
        if (m_isZoomAnimating)
        {
            const auto renderConfig = Mandelbrot::AnimationRenderConfig(m_config);
            m_renderer->Submit(renderConfig, !continueAnimation, GetLiveColorRequest());
        }
        else
        {
            m_renderer->Submit(m_config, !continueAnimation);
        }
    }

    void MainWindow::OnRenderCompleted()
    {
        if (m_isClosed || !m_renderer) return;
        const bool preserveMotion = m_isZoomAnimating && m_hasCurrentFrame && m_hasPresentation;

        if (preserveMotion)
        {
            // Immediately drain completed work so the worker starts the next frame without
            // waiting for VSync, then swap bitmap + transform atomically inside OnZoomRendering.
            auto result = m_renderer->TakeCompleted(
                m_stagedFrame.iterations,
                {},
                &m_stagedFrame.samples,
                &m_stagedFrame.pixels);
            if (!result) return;
            if (result->error)
            {
                m_stagedFrame.hasFrame = false;
                StopZoomAnimation(false);
                m_renderer->Cancel();
                HudTimingText().Text(L"Fractal rendering failed. Try another view or a lower iteration count.");
                return;
            }
            m_zoomPacer.RecordFrameTurnaround(result->elapsedMs + result->colorElapsedMs + 2.0);
            m_stagedFrame.result = std::move(*result);
            m_stagedFrame.hasFrame = true;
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
            if (m_isZoomAnimating) StopZoomAnimation(false);
            m_renderer->Cancel();
            HudTimingText().Text(L"Fractal rendering failed. Try another view or a lower iteration count.");
            return;
        }

        m_displayedConfig = result->config;
        m_hasCurrentFrame = true;
        m_lastFractalTimeMs = result->elapsedMs;
        if (!m_bitmap || m_bitmap.PixelWidth() != result->config.width || m_bitmap.PixelHeight() != result->config.height)
        {
            m_bitmap = WriteableBitmap(result->config.width, result->config.height);
            FractalImage().Source(m_bitmap);
        }

        const auto colorStart = std::chrono::high_resolution_clock::now();
        if (result->hasColoredPixels && result->paletteVersion == m_paletteVersion)
        {
            UploadPixelsToBitmap(m_bitmap, m_displayedPixels);
            const auto colorEnd = std::chrono::high_resolution_clock::now();
            m_lastColorTimeMs = result->colorElapsedMs +
                std::chrono::duration<double, std::milli>(colorEnd - colorStart).count();
        }
        else
        {
            RecolorBitmap(m_bitmap, m_displayedConfig, m_iterations, m_subpixelSamples);
            const auto colorEnd = std::chrono::high_resolution_clock::now();
            m_lastColorTimeMs = std::chrono::duration<double, std::milli>(colorEnd - colorStart).count();
        }

        ApplyPresentationTransform();
        m_lastHudUpdateTime = std::chrono::steady_clock::now();
        UpdateHud(m_lastFractalTimeMs, m_lastColorTimeMs);
        StartShaderWarmup();
    }

    void MainWindow::OnZoomRendering()
    {
        if (m_isClosed || !m_isZoomAnimating)
        {
            m_renderingRevoker.revoke();
            return;
        }

        const auto now = std::chrono::steady_clock::now();
        double dt = std::chrono::duration<double>(now - m_lastZoomFrameTime).count();
        m_lastZoomFrameTime = now;
        dt = std::clamp(dt, 0.001, 0.050);

        // A resize or manual jump needs its first valid frame before motion can resume.
        if (!m_hasCurrentFrame || !m_hasPresentation)
        {
            return;
        }

        // 1. Atomically swap any staged completed frame into the bitmap right before
        //    updating the visual transform on this VSync commit.
        if (m_stagedFrame.hasFrame)
        {
            m_stagedFrame.hasFrame = false;
            if (Mandelbrot::FrameCoversViewport(m_stagedFrame.result.config, m_config))
            {
                m_iterations.swap(m_stagedFrame.iterations);
                m_subpixelSamples.swap(m_stagedFrame.samples);
                m_displayedPixels.swap(m_stagedFrame.pixels);
                m_displayedConfig = m_stagedFrame.result.config;
                m_lastFractalTimeMs = m_stagedFrame.result.elapsedMs;

                if (!m_bitmap ||
                    m_bitmap.PixelWidth() != m_displayedConfig.width ||
                    m_bitmap.PixelHeight() != m_displayedConfig.height)
                {
                    m_bitmap = WriteableBitmap(m_displayedConfig.width, m_displayedConfig.height);
                    FractalImage().Source(m_bitmap);
                }

                const auto copyStart = std::chrono::high_resolution_clock::now();
                if (m_stagedFrame.result.hasColoredPixels &&
                    m_stagedFrame.result.paletteVersion == m_paletteVersion)
                {
                    UploadPixelsToBitmap(m_bitmap, m_displayedPixels);
                    const auto copyEnd = std::chrono::high_resolution_clock::now();
                    m_lastColorTimeMs = m_stagedFrame.result.colorElapsedMs +
                        std::chrono::duration<double, std::milli>(copyEnd - copyStart).count();
                }
                else
                {
                    RecolorBitmap(m_bitmap, m_displayedConfig, m_iterations, m_subpixelSamples);
                    const auto copyEnd = std::chrono::high_resolution_clock::now();
                    m_lastColorTimeMs = std::chrono::duration<double, std::milli>(copyEnd - copyStart).count();
                }

                // Retarget hysteresis counts completed frames, not display VSyncs.
                ++m_framesSinceRetarget;
                if (m_autoPickInterestingTarget && m_zoomInDirection &&
                    (!m_hasActiveRandomTarget ||
                     (m_framesSinceRetarget >= 15 &&
                      Mandelbrot::MandelbrotEngine::ShouldRetargetZoom(
                          m_displayedConfig, m_iterations, m_zoomTargetX, m_zoomTargetY))))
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
        auto probeCamera = m_config;
        Mandelbrot::MandelbrotEngine::StepZoomAnimation(
            probeCamera,
            m_zoomTargetX,
            m_zoomTargetY,
            std::exp2((m_zoomInDirection ? 1.0 : -1.0) * probeSpeed * dt),
            panBlend);
        const double spanX = 3.0 / m_config.zoom;
        const double aspect = (m_config.width > 0 && m_config.height > 0)
            ? (static_cast<double>(m_config.height) / static_cast<double>(m_config.width))
            : 1.0;
        const double spanY = spanX * aspect;
        const bool jump = std::abs((probeCamera.hpCenterX - m_config.hpCenterX).ToDouble()) > spanX * 2.0 ||
            std::abs((probeCamera.hpCenterY - m_config.hpCenterY).ToDouble()) > spanY * 2.0;

        const double brake = jump ? 1.0 : Mandelbrot::DirectionalFrameBrake(m_displayedConfig, m_config, probeCamera);
        const double inFlightMs = m_renderer ? m_renderer->ActiveRenderElapsedMs() : 0.0;
        const double speed = m_zoomPacer.AdvanceSpeed(m_zoomSpeed, dt, inFlightMs, brake);
        const double exponent = (m_zoomInDirection ? 1.0 : -1.0) * speed * dt;
        const double factor = std::exp2(exponent);

        auto nextCamera = m_config;
        Mandelbrot::MandelbrotEngine::StepZoomAnimation(
            nextCamera, m_zoomTargetX, m_zoomTargetY, factor, panBlend);
        m_config = jump ? nextCamera : Mandelbrot::LimitCameraToFrame(m_displayedConfig, m_config, nextCamera);

        const bool canContinue = m_zoomInDirection
            ? m_config.zoom < Mandelbrot::MandelbrotEngine::MaxZoom
            : m_config.zoom > Mandelbrot::MandelbrotEngine::MinZoom;

        if (m_autoScaleIterations)
        {
            const int rawRecommended = Mandelbrot::MandelbrotEngine::RecommendMaxIterations(
                m_config.zoom, m_config.fractalType, m_baseIterations);
            if (rawRecommended != m_config.maxIterations)
            {
                m_config.maxIterations = rawRecommended;
            }
        }

        m_config.edgeRefine = true;
        m_config.renderStride = 2;

        // 3. Apply transform on this VSync and queue the next predictive background render.
        if (jump)
        {
            RenderFractal(false);
        }
        else
        {
            ApplyPresentationTransform();
            if (m_renderer)
            {
                auto predicted = Mandelbrot::PredictAnimationRenderConfig(
                    m_config,
                    m_zoomTargetX,
                    m_zoomTargetY,
                    m_zoomInDirection,
                    speed,
                    panBlend,
                    m_zoomPacer.PredictiveLeadSeconds());
                if (m_autoScaleIterations)
                {
                    const auto predictedView = Mandelbrot::FrameViewport(
                        predicted, m_currentPixelWidth, m_currentPixelHeight);
                    predicted.maxIterations = Mandelbrot::MandelbrotEngine::RecommendMaxIterations(
                        predictedView.zoom, predicted.fractalType, m_baseIterations);
                }
                m_renderer->Submit(predicted, false, GetLiveColorRequest());
            }
        }

        // 4. Throttle HUD text and slider updates to ~10 Hz so XAML layout never stutters VSync.
        if (now - m_lastHudUpdateTime >= std::chrono::milliseconds(100))
        {
            m_lastHudUpdateTime = now;
            UpdateHud(m_lastFractalTimeMs, m_lastColorTimeMs);
            if (m_autoScaleIterations)
            {
                SyncMaxIterationsUi(m_config.maxIterations, 10);
            }
            if (m_animateTimer && m_animateTimer.IsEnabled())
            {
                ScopedEventSuppress suppress(m_suppressEventDepth);
                if (PhaseSlider()) PhaseSlider().Value(m_phaseOffset);
                if (PhaseValueText()) PhaseValueText().Text(FormatFloat(m_phaseOffset, 2));
            }
        }

        if (!canContinue)
        {
            StopZoomAnimation();
        }
    }

    Mandelbrot::MandelbrotConfig MainWindow::PresentationCamera() const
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
        if (m_imageElementWidth != m_displayedConfig.width || m_imageElementHeight != m_displayedConfig.height)
        {
            m_imageElementWidth = m_displayedConfig.width;
            m_imageElementHeight = m_displayedConfig.height;
            FractalImage().Width(m_displayedConfig.width);
            FractalImage().Height(m_displayedConfig.height);
        }
        const auto targetView = m_isZoomAnimating
            ? m_config
            : Mandelbrot::FrameViewport(m_displayedConfig, m_currentPixelWidth, m_currentPixelHeight);
        const auto t = Mandelbrot::FrameToViewport(m_displayedConfig, targetView);
        const float scale = (std::isfinite(t.scale) && t.scale > 0.0) ? static_cast<float>(t.scale) : 1.0f;
        const float tx = std::isfinite(t.x) ? static_cast<float>(t.x) : 0.0f;
        const float ty = std::isfinite(t.y) ? static_cast<float>(t.y) : 0.0f;
        FractalImage().Scale(float3{ scale, scale, 1.0f });
        FractalImage().Translation(float3{ tx, ty, 0.0f });
        m_presentedCamera = targetView;
        m_hasPresentation = true;
        if (m_juliaVisible) UpdateJuliaMarker();
    }

    void MainWindow::UploadPixelsToBitmap(WriteableBitmap const& bitmap, const std::vector<uint32_t>& pixels)
    {
        if (!bitmap || pixels.empty()) return;
        const size_t totalPixels = static_cast<size_t>(bitmap.PixelWidth()) * static_cast<size_t>(bitmap.PixelHeight());
        if (pixels.size() < totalPixels) return;

        auto buffer = bitmap.PixelBuffer();
        auto byteAccess = buffer.as<::Windows::Storage::Streams::IBufferByteAccess>();

        uint8_t* pRawBytes = nullptr;
        if (FAILED(byteAccess->Buffer(&pRawBytes)) || !pRawBytes) return;

        std::memcpy(pRawBytes, pixels.data(), totalPixels * sizeof(uint32_t));
        bitmap.Invalidate();
    }

    void MainWindow::RecolorBuffer(bool includeJulia)
    {
        ++m_paletteVersion;
        m_cachedLiveColorRequest.reset();
        RecolorBitmap(m_bitmap, m_displayedConfig, m_iterations, m_subpixelSamples);
        if (includeJulia && m_juliaVisible)
            RecolorBitmap(m_juliaBitmap, m_juliaDisplayedConfig, m_juliaIterations, m_juliaSamples);
    }

    void MainWindow::RecolorBitmap(WriteableBitmap const& bitmap, const Mandelbrot::MandelbrotConfig& config,
        const std::vector<float>& iterations, const std::vector<Mandelbrot::SubpixelSamples>& samples)
    {
        if (!bitmap || iterations.empty()) return;

        const size_t totalPixels = static_cast<size_t>(bitmap.PixelWidth()) * static_cast<size_t>(bitmap.PixelHeight());
        if (iterations.size() < totalPixels) return;

        auto buffer = bitmap.PixelBuffer();
        auto byteAccess = buffer.as<::Windows::Storage::Streams::IBufferByteAccess>();

        uint8_t* pRawBytes = nullptr;
        if (FAILED(byteAccess->Buffer(&pRawBytes)) || !pRawBytes) return;

        uint32_t* pPixels = reinterpret_cast<uint32_t*>(pRawBytes);

        const auto colorReq = GetLiveColorRequest();
        colorReq->palette.theme.Recolor(
            iterations,
            pPixels,
            totalPixels,
            colorReq->palette,
            Mandelbrot::RecolorContext{
                config.fractalType,
                config.width,
                &samples,
                true
            });

        bitmap.Invalidate();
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
        if (config.zoom >= Mandelbrot::MandelbrotEngine::DeepZoomThreshold)
        {
            zoomLabel += L" [1024-bit Perturbation]";
        }
        if (m_isZoomAnimating)
        {
            if (m_zoomInDirection && m_autoPickInterestingTarget)
            {
                zoomLabel += L" [Auto-Exploring]";
            }
            else
            {
                zoomLabel += m_zoomInDirection ? L" [Zooming In]" : L" [Zooming Out]";
            }
        }
        HudZoomText().Text(zoomLabel);

        std::wostringstream timing;
        timing << L"Fractal: " << std::fixed << std::setprecision(1) << fractalTimeMs
               << L" ms | Color: " << std::fixed << std::setprecision(1) << colorTimeMs
               << L" ms | Iter: " << m_displayedConfig.maxIterations;
        HudTimingText().Text(timing.str());
    }

    void MainWindow::OnFractalTypeSelectionChanged(IInspectable const&, SelectionChangedEventArgs const&)
    {
        if (IsSuppressingEvents()) return;

        if (m_isZoomAnimating)
        {
            StopZoomAnimation(false);
        }

        const int index = FractalTypeComboBox().SelectedIndex();
        const auto& types = Mandelbrot::GetAllFractalTypes();
        if (index >= 0 && index < static_cast<int>(types.size()))
        {
            const auto type = types[index];
            m_config.fractalType = type;
            const auto& desc = Mandelbrot::GetFractalDescriptor(type);
            const bool supportsJulia = desc.supportsJulia;
            JuliaOptionsPanel().Visibility(supportsJulia ? Visibility::Visible : Visibility::Collapsed);
            if (!supportsJulia) ShowJuliaToggle().IsOn(false);

            if (ColoringModeComboBox())
            {
                const bool supportsOrbitColoring = desc.supportsOrbitColoring;
                ColoringModeComboBox().IsEnabled(supportsOrbitColoring);
                ColoringModeComboBox().Header(box_value(
                    supportsOrbitColoring ? L"Orbit Coloring Style" : L"Orbit Coloring Style (N/A for Newton)"));
            }

            const auto typeName = Mandelbrot::GetFractalTypeName(type);
            HudTitleText().Text(winrt::hstring(typeName));
            Title(winrt::hstring(L"Fractal Studio - " + typeName));

            PopulateBookmarks();

            const auto& bookmarks = Mandelbrot::GetBookmarks(type);
            if (!bookmarks.empty())
            {
                ApplyBookmark(bookmarks[0]);
            }

            if (supportsJulia)
            {
                UpdateJuliaLayout();
                if (m_juliaVisible)
                {
                    SelectJuliaParameter(m_config.hpCenterX, m_config.hpCenterY);
                }
            }

            SyncTargetInputsFromCenter();
            RenderFractal();
        }
    }

    void MainWindow::OnBookmarkSelectionChanged(IInspectable const&, SelectionChangedEventArgs const&)
    {
        if (IsSuppressingEvents()) return;

        if (m_isZoomAnimating)
        {
            StopZoomAnimation(false);
        }

        const int index = BookmarksComboBox().SelectedIndex();
        const auto& bookmarks = Mandelbrot::GetBookmarks(m_config.fractalType);
        if (index >= 0 && index < static_cast<int>(bookmarks.size()))
        {
            ApplyBookmark(bookmarks[index]);
            SyncTargetInputsFromCenter();
            RenderFractal();
        }
    }

    void MainWindow::OnIterationsSliderChanged(IInspectable const&, Primitives::RangeBaseValueChangedEventArgs const& e)
    {
        const int iter = static_cast<int>(e.NewValue());
        if (IterationsValueText())
        {
            IterationsValueText().Text(winrt::to_hstring(iter));
        }

        if (IsSuppressingEvents()) return;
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
            const int recommended = Mandelbrot::MandelbrotEngine::RecommendMaxIterations(
                m_config.zoom, m_config.fractalType, m_baseIterations);
            m_config.maxIterations = recommended;
            SyncMaxIterationsUi(recommended);
            RenderFractal();
        }
        RefreshJuliaSettings();
    }

    void MainWindow::OnSmoothToggleChanged(IInspectable const&, RoutedEventArgs const&)
    {
        if (IsSuppressingEvents() || !SmoothToggle()) return;
        m_config.smooth = SmoothToggle().IsOn();
        RenderFractal();
        RefreshJuliaSettings();
    }

    void MainWindow::OnColoringModeSelectionChanged(IInspectable const&, SelectionChangedEventArgs const&)
    {
        if (IsSuppressingEvents() || !ColoringModeComboBox()) return;
        const int index = ColoringModeComboBox().SelectedIndex();
        const auto modes = Mandelbrot::GetAllColoringModes();
        if (index < 0 || index >= static_cast<int>(modes.size())) return;
        if (m_config.coloringMode == modes[index]) return;
        m_config.coloringMode = modes[index];
        if (!Mandelbrot::GetFractalDescriptor(m_config.fractalType).supportsOrbitColoring) return;
        RenderFractal();
        RefreshJuliaSettings();
    }
}
