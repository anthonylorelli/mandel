#include "pch.h"
#include "MainWindow.xaml.h"
#include "FramePresentation.h"
#include "ViewState.h"
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <cstring>
#include <exception>
#pragma comment(lib, "uuid.lib")

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace winrt::Windows::Foundation;

namespace winrt::MandelbrotViewer::implementation
{
    namespace
    {
        hstring FormatImageElapsedTime(double seconds)
        {
            const uint64_t tenths = static_cast<uint64_t>(std::max(0.0, std::floor(seconds * 10.0 + 0.5)));
            std::wostringstream text;
            text << std::setfill(L'0') << std::setw(2) << (tenths / 36000) << L":"
                 << std::setw(2) << ((tenths / 600) % 60) << L":"
                 << std::setw(2) << ((tenths / 10) % 60) << L"."
                 << (tenths % 10);
            return hstring(text.str());
        }

        std::wstring SanitizeFileBaseName(std::wstring_view name)
        {
            std::wstring out;
            out.reserve(name.size());
            bool prevUnderscore = false;
            for (wchar_t ch : name)
            {
                if ((ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9'))
                {
                    out.push_back(ch);
                    prevUnderscore = false;
                }
                else if (ch == L' ' || ch == L'-' || ch == L'_')
                {
                    if (!out.empty() && !prevUnderscore)
                    {
                        out.push_back(L'_');
                        prevUnderscore = true;
                    }
                }
            }
            while (!out.empty() && out.back() == L'_')
            {
                out.pop_back();
            }
            return out.empty() ? std::wstring(L"Fractal") : out;
        }
    }

    void MainWindow::UpdateExportButtonsEnabled()
    {
        if (m_isClosed) return;
        const bool enabled = !IsBlockingExportActive() && !IsExportDialogOpen();
        if (ExportMovieButton()) ExportMovieButton().IsEnabled(enabled);
        if (ExportImageButton()) ExportImageButton().IsEnabled(enabled);
    }

    winrt::Windows::Foundation::IAsyncAction MainWindow::OnExportImageClick(IInspectable const&, RoutedEventArgs const&)
    {
        co_await ExportViewport(false);
    }

    winrt::Windows::Foundation::IAsyncAction MainWindow::ExportViewport(bool julia)
    {
        if (m_isClosed || IsBlockingExportActive() || IsExportDialogOpen() ||
            (julia ? (!m_juliaBitmap || !m_juliaHasFrame) : (!m_bitmap || !m_hasPresentation)))
        {
            co_return;
        }

        auto lifetime = get_strong();
        m_imageExporting = true;
        UpdateExportButtonsEnabled();

        try
        {
            // Snapshot viewport pixels and camera state before the first suspension so
            // animations or window resizes cannot invalidate the captured view.
            const auto view = julia ? m_juliaDisplayedConfig : PresentationCamera();
            const auto frame = julia ? m_juliaDisplayedConfig : m_displayedConfig;
            const auto bitmap = julia ? m_juliaBitmap : m_bitmap;
            auto buffer = bitmap.PixelBuffer();
            auto byteAccess = buffer.as<::Windows::Storage::Streams::IBufferByteAccess>();
            uint8_t* pRaw = nullptr;
            winrt::check_hresult(byteAccess->Buffer(&pRaw));
            if (!pRaw) throw winrt::hresult_error(E_FAIL, L"Unable to read the viewport image.");
            const auto viewportBytes = Mandelbrot::SnapshotViewport(pRaw, frame, view);

            Mandelbrot::ImagePlan plan;
            plan.view = view;
            plan.palette.theme = m_theme;
            plan.palette.frequency = m_frequency;
            plan.palette.phaseOffset = m_phaseOffset;
            plan.palette.invert = m_invertColors;
            plan.palette.interiorColor = m_interiorColor;
            plan.palette.lighting = m_lighting;
            plan.palette.histogramEqualize = m_histogramEqualize;
            plan.useGpu = true;
            if (m_autoScaleIterations)
            {
                plan.view.maxIterations = Mandelbrot::MandelbrotEngine::RecommendMaxIterations(
                    plan.view.zoom, plan.view.fractalType, m_baseIterations);
            }

            StackPanel settings;
            settings.Spacing(10);

            TextBlock help;
            help.Text(L"Save the current viewport immediately, or render a full-quality 4x supersampled PNG up to 16K UHD in memory-bounded horizontal bands.");
            help.TextWrapping(TextWrapping::Wrap);
            settings.Children().Append(help);

            ComboBox resolution;
            resolution.Header(box_value(L"Resolution"));
            resolution.HorizontalAlignment(HorizontalAlignment::Stretch);
            {
                std::wostringstream vpLabel;
                vpLabel << L"Current Viewport - " << view.width << L" x " << view.height;
                resolution.Items().Append(box_value(vpLabel.str()));
            }
            for (const auto& item : Mandelbrot::ImageResolutions)
            {
                resolution.Items().Append(box_value(item.label));
            }
            resolution.Items().Append(box_value(L"Custom resolution..."));
            constexpr int kPresetOffset = 1;
            const int customIndex = kPresetOffset + static_cast<int>(Mandelbrot::ImageResolutions.size());
            // Default to 4K UHD (index 3 in ImageResolutions -> index 4 in ComboBox).
            resolution.SelectedIndex(kPresetOffset + 3);
            settings.Children().Append(resolution);

            Grid customGrid;
            customGrid.ColumnSpacing(10);
            customGrid.Visibility(Visibility::Collapsed);
            ColumnDefinition col0;
            col0.Width(GridLength{ 1.0, GridUnitType::Star });
            ColumnDefinition col1;
            col1.Width(GridLength{ 1.0, GridUnitType::Star });
            customGrid.ColumnDefinitions().Append(col0);
            customGrid.ColumnDefinitions().Append(col1);

            NumberBox customWidth;
            customWidth.Header(box_value(L"Width (px)"));
            customWidth.Minimum(1);
            customWidth.Maximum(Mandelbrot::MaxStillImageDimension);
            customWidth.Value(Mandelbrot::DefaultStillImageWidth);
            customWidth.SmallChange(64);
            customWidth.SpinButtonPlacementMode(NumberBoxSpinButtonPlacementMode::Inline);
            Grid::SetColumn(customWidth, 0);
            customGrid.Children().Append(customWidth);

            NumberBox customHeight;
            customHeight.Header(box_value(L"Height (px)"));
            customHeight.Minimum(1);
            customHeight.Maximum(Mandelbrot::MaxStillImageDimension);
            customHeight.Value(Mandelbrot::DefaultStillImageHeight);
            customHeight.SmallChange(64);
            customHeight.SpinButtonPlacementMode(NumberBoxSpinButtonPlacementMode::Inline);
            Grid::SetColumn(customHeight, 1);
            customGrid.Children().Append(customHeight);
            settings.Children().Append(customGrid);

            TextBlock summaryText;
            summaryText.TextWrapping(TextWrapping::Wrap);
            settings.Children().Append(summaryText);

            TextBlock errorText;
            errorText.TextWrapping(TextWrapping::Wrap);
            settings.Children().Append(errorText);

            const int vpW = view.width;
            const int vpH = view.height;
            const auto updateSummary = [
                weakRes = make_weak(resolution),
                weakCustomGrid = make_weak(customGrid),
                weakCustomW = make_weak(customWidth),
                weakCustomH = make_weak(customHeight),
                weakSummary = make_weak(summaryText),
                weakError = make_weak(errorText),
                customIndex, vpW, vpH]()
            {
                auto resCtrl = weakRes.get();
                auto gridCtrl = weakCustomGrid.get();
                auto wCtrl = weakCustomW.get();
                auto hCtrl = weakCustomH.get();
                auto sumCtrl = weakSummary.get();
                if (!resCtrl || !gridCtrl || !wCtrl || !hCtrl || !sumCtrl) return;
                if (auto errCtrl = weakError.get()) errCtrl.Text(L"");

                const int idx = resCtrl.SelectedIndex();
                const bool isCustom = (idx == customIndex);
                gridCtrl.Visibility(isCustom ? Visibility::Visible : Visibility::Collapsed);

                int w = vpW;
                int h = vpH;
                if (idx >= kPresetOffset && idx < customIndex)
                {
                    const auto& preset = Mandelbrot::ImageResolutions[static_cast<size_t>(idx - kPresetOffset)];
                    w = preset.width;
                    h = preset.height;
                }
                else if (isCustom)
                {
                    w = std::isfinite(wCtrl.Value())
                        ? std::clamp(static_cast<int>(std::floor(wCtrl.Value())), 1, Mandelbrot::MaxStillImageDimension)
                        : Mandelbrot::DefaultStillImageWidth;
                    h = std::isfinite(hCtrl.Value())
                        ? std::clamp(static_cast<int>(std::floor(hCtrl.Value())), 1, Mandelbrot::MaxStillImageDimension)
                        : Mandelbrot::DefaultStillImageHeight;
                }

                const uint64_t pixels = static_cast<uint64_t>(std::max(1, w)) * static_cast<uint64_t>(std::max(1, h));
                const double mp = static_cast<double>(pixels) / 1e6;
                std::wostringstream summary;
                summary << L"Output: " << w << L" x " << h << L" (" << std::fixed << std::setprecision(1) << mp << L" MP)";
                if (idx == 0)
                {
                    summary << L" \u2014 instant snapshot of the current viewport.";
                }
                else if (pixels > Mandelbrot::MaxStillImagePixels)
                {
                    summary << L" \u2014 exceeds the 151 MP still-image limit (max 16384 per side, e.g. 15360 x 8640).";
                }
                else if (pixels >= 50'000'000ULL)
                {
                    summary << L" \u2014 ultra-high-resolution banded render. Rendering may take longer and produce a large PNG.";
                }
                else
                {
                    summary << L" \u2014 banded GPU/CPU 4x supersampled PNG render.";
                }
                sumCtrl.Text(summary.str());
            };
            updateSummary();
            resolution.SelectionChanged([updateSummary](auto&&, auto&&) { updateSummary(); });
            customWidth.ValueChanged([updateSummary](auto&&, auto&&) { updateSummary(); });
            customHeight.ValueChanged([updateSummary](auto&&, auto&&) { updateSummary(); });

            ScrollViewer scroller;
            scroller.Content(settings);
            scroller.MaxHeight(460);

            ContentDialog dialog;
            dialog.XamlRoot(WindowRoot().XamlRoot());
            dialog.RequestedTheme(WindowRoot().ActualTheme());
            dialog.Title(box_value(julia ? L"Export Julia Image (PNG)" : L"Export Image (PNG)"));
            dialog.Content(scroller);
            dialog.PrimaryButtonText(L"Choose File...");
            dialog.CloseButtonText(L"Cancel");

            auto dialogThemeRevoker = WindowRoot().ActualThemeChanged(
                winrt::auto_revoke,
                [weakDialog = make_weak(dialog), weakRoot = make_weak(WindowRoot())](auto&&, auto&&)
                {
                    if (auto dlg = weakDialog.get())
                    {
                        if (auto root = weakRoot.get()) dlg.RequestedTheme(root.ActualTheme());
                    }
                });

            bool useViewportSnapshot = false;
            std::wstring fileSuffix = L"4K";

            const auto clickToken = dialog.PrimaryButtonClick([&](auto&&, ContentDialogButtonClickEventArgs const& args)
            {
                try
                {
                    const int idx = resolution.SelectedIndex();
                    if (idx == 0)
                    {
                        useViewportSnapshot = true;
                        fileSuffix = L"Capture";
                    }
                    else if (idx >= kPresetOffset && idx < customIndex)
                    {
                        useViewportSnapshot = false;
                        const auto& preset = Mandelbrot::ImageResolutions[static_cast<size_t>(idx - kPresetOffset)];
                        plan.width = preset.width;
                        plan.height = preset.height;
                        fileSuffix = preset.fileSuffix;
                        plan.Validate();
                    }
                    else if (idx == customIndex)
                    {
                        useViewportSnapshot = false;
                        const double wVal = customWidth.Value();
                        const double hVal = customHeight.Value();
                        if (!std::isfinite(wVal) || wVal < 1.0 || wVal > Mandelbrot::MaxStillImageDimension || wVal != std::floor(wVal))
                            throw std::invalid_argument("Enter a whole pixel width between 1 and 16384.");
                        if (!std::isfinite(hVal) || hVal < 1.0 || hVal > Mandelbrot::MaxStillImageDimension || hVal != std::floor(hVal))
                            throw std::invalid_argument("Enter a whole pixel height between 1 and 16384.");
                        plan.width = static_cast<int>(wVal);
                        plan.height = static_cast<int>(hVal);
                        fileSuffix = std::to_wstring(plan.width) + L"x" + std::to_wstring(plan.height);
                        plan.Validate();
                    }
                    else
                    {
                        throw std::invalid_argument("Select a valid output resolution.");
                    }
                }
                catch (const std::exception& error)
                {
                    errorText.Text(to_hstring(error.what()));
                    args.Cancel(true);
                }
            });

            const auto dialogResult = co_await dialog.ShowAsync();
            dialog.PrimaryButtonClick(clickToken);

            if (dialogResult == ContentDialogResult::Primary && !m_isClosed)
            {
                HWND hwnd{};
                auto windowNative = try_as<IWindowNative>();
                if (!windowNative) throw winrt::hresult_no_interface();
                check_hresult(windowNative->get_WindowHandle(&hwnd));

                com_ptr<IFileSaveDialog> picker;
                check_hresult(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IFileSaveDialog), picker.put_void()));
                const COMDLG_FILTERSPEC filter{ L"PNG Image (*.png)", L"*.png" };
                check_hresult(picker->SetFileTypes(1, &filter));
                check_hresult(picker->SetDefaultExtension(L"png"));

                const auto& desc = Mandelbrot::GetFractalDescriptor(frame.fractalType);
                const std::wstring baseName = julia
                    ? SanitizeFileBaseName(desc.juliaDisplayName ? std::wstring(desc.juliaDisplayName) : std::wstring(L"Julia Set"))
                    : SanitizeFileBaseName(Mandelbrot::GetFractalTypeName(frame.fractalType));
                const std::wstring suggestedName = baseName + L"_" + fileSuffix + L".png";
                check_hresult(picker->SetFileName(suggestedName.c_str()));
                check_hresult(picker->SetTitle(julia ? L"Save Julia Image" : L"Save Fractal Image"));

                FILEOPENDIALOGOPTIONS options{};
                check_hresult(picker->GetOptions(&options));
                check_hresult(picker->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_STRICTFILETYPES | FOS_OVERWRITEPROMPT));

                const HRESULT choice = picker->Show(hwnd);
                if (choice != HRESULT_FROM_WIN32(ERROR_CANCELLED)) check_hresult(choice);
                if (SUCCEEDED(choice) && !m_isClosed)
                {
                    com_ptr<IShellItem> file;
                    check_hresult(picker->GetResult(file.put()));
                    PWSTR rawPath{};
                    check_hresult(file->GetDisplayName(SIGDN_FILESYSPATH, &rawPath));
                    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> path(rawPath, CoTaskMemFree);

                    const std::wstring destPath(path.get());
                    if (useViewportSnapshot)
                    {
                        const size_t pixelCount = static_cast<size_t>(view.width) * static_cast<size_t>(view.height);
                        if (viewportBytes.size() != pixelCount * sizeof(uint32_t))
                        {
                            throw std::runtime_error("Viewport pixel buffer size mismatch.");
                        }
                        std::vector<uint32_t> alignedPixels(pixelCount);
                        std::memcpy(alignedPixels.data(), viewportBytes.data(), viewportBytes.size());

                        std::exception_ptr writeError;
                        {
                            winrt::apartment_context uiThread;
                            const int snapW = view.width;
                            const int snapH = view.height;
                            co_await winrt::resume_background();
                            try
                            {
                                Mandelbrot::WritePngFile(destPath, snapW, snapH, alignedPixels.data());
                            }
                            catch (...)
                            {
                                writeError = std::current_exception();
                            }
                            co_await uiThread;
                        }
                        if (writeError)
                        {
                            std::rethrow_exception(writeError);
                        }
                        if (!m_isClosed)
                        {
                            (julia ? JuliaTimingText() : HudTimingText()).Text(L"Viewport image exported.");
                        }
                    }
                    else
                    {
                        const int exportWidth = plan.width;
                        const int exportHeight = plan.height;
                        auto exporter = std::make_unique<Mandelbrot::ImageExporter>(std::move(plan), destPath);

                        if (m_isZoomAnimating) StopZoomAnimation(false);
                        StopJuliaTravel(false);
                        if (m_animateTimer) m_animateTimer.Stop();
                        if (AnimateToggle()) AnimateToggle().IsChecked(false);
                        if (m_renderer) m_renderer->Cancel();
                        if (m_juliaRenderer) m_juliaRenderer->Cancel();

                        m_imageExportWidth = exportWidth;
                        m_imageExportHeight = exportHeight;
                        m_imageExportJulia = julia;
                        m_imageCancelRequested = false;
                        m_imagePreviewBitmap = nullptr;
                        m_imageExporter = std::move(exporter);

                        ViewportLayout().Visibility(Visibility::Collapsed);
                        SidebarBorder().Visibility(Visibility::Collapsed);
                        ExportOverlayTitleText().Text(julia ? L"Exporting High-Resolution Julia Image" : L"Exporting High-Resolution Image");
                        MoviePreviewImage().Source(nullptr);
                        Automation::AutomationProperties::SetName(MoviePreviewImage(), L"Progressive image preview");
                        MoviePreviewText().Text(L"Rendering horizontal bands. Progressive preview updates as bands complete.");
                        MovieCancelButton().Content(box_value(L"Cancel Export"));
                        MovieCancelButton().IsEnabled(true);
                        MovieElapsedText().Text(L"Elapsed time: 00:00:00.0");
                        MovieStatusText().Text(L"Rendering...");
                        MovieProgressBar().Value(0);
                        Automation::AutomationProperties::SetName(MovieProgressBar(), L"Image export progress");
                        MovieProgressOverlay().Visibility(Visibility::Visible);
                        MovieCancelButton().Focus(FocusState::Programmatic);

                        if (!m_imageProgressTimer)
                        {
                            m_imageProgressTimer = DispatcherTimer();
                            m_imageProgressTimer.Interval(std::chrono::milliseconds(100));
                            auto weak = get_weak();
                            m_imageProgressTimer.Tick([weak](auto&&, auto&&)
                            {
                                if (auto window = weak.get()) window->UpdateImageProgress();
                            });
                        }
                        m_imageProgressTimer.Start();
                        UpdateImageProgress();
                    }
                }
            }
        }
        catch (const winrt::hresult_error& error)
        {
            if (!m_isClosed) (julia ? JuliaTimingText() : HudTimingText()).Text(L"Image export failed: " + error.message());
        }
        catch (const std::exception& error)
        {
            if (!m_isClosed) (julia ? JuliaTimingText() : HudTimingText()).Text(L"Image export failed: " + to_hstring(error.what()));
        }

        m_imageExporting = false;
        UpdateExportButtonsEnabled();
    }

    void MainWindow::UpdateImageProgress()
    {
        if (m_isClosed || !m_imageExporter) return;
        const auto progress = m_imageExporter->Progress();
        const double pct = (progress.totalRows > 0)
            ? (100.0 * static_cast<double>(std::clamp(progress.completedRows, 0, progress.totalRows)) / static_cast<double>(progress.totalRows))
            : 100.0;
        MovieProgressBar().Value(pct);

        const double mp = (static_cast<double>(m_imageExportWidth) * static_cast<double>(m_imageExportHeight)) / 1e6;
        std::wostringstream rendered;
        rendered << L"Rendered " << progress.completedRows << L" / " << progress.totalRows << L" rows ("
                 << std::fixed << std::setprecision(1) << pct << L"%)  |  "
                 << m_imageExportWidth << L" x " << m_imageExportHeight << L" (" << mp << L" MP)";
        MovieRenderedText().Text(rendered.str());
        MovieElapsedText().Text(L"Elapsed time: " + FormatImageElapsedTime(progress.elapsedSeconds));

        if (auto preview = m_imageExporter->TakePreview())
        {
            if (preview->width > 0 && preview->height > 0 &&
                preview->pixels.size() == static_cast<size_t>(preview->width) * static_cast<size_t>(preview->height))
            {
                try
                {
                    if (!m_imagePreviewBitmap ||
                        m_imagePreviewBitmap.PixelWidth() != preview->width ||
                        m_imagePreviewBitmap.PixelHeight() != preview->height)
                    {
                        m_imagePreviewBitmap = Media::Imaging::WriteableBitmap(preview->width, preview->height);
                        MoviePreviewImage().Source(m_imagePreviewBitmap);
                    }
                    auto bytes = m_imagePreviewBitmap.PixelBuffer().as<::Windows::Storage::Streams::IBufferByteAccess>();
                    uint8_t* raw{};
                    check_hresult(bytes->Buffer(&raw));
                    if (raw)
                    {
                        std::memcpy(raw, preview->pixels.data(), preview->pixels.size() * sizeof(uint32_t));
                        m_imagePreviewBitmap.Invalidate();
                        std::wostringstream previewText;
                        previewText << L"Progressive preview: " << preview->completedRows << L" / " << preview->totalRows << L" rows rendered";
                        MoviePreviewText().Text(previewText.str());
                    }
                }
                catch (...) {}
            }
        }

        if (progress.finished)
        {
            if (m_imageProgressTimer) m_imageProgressTimer.Stop();
            m_imageCancelRequested = false;
            MovieStatusText().Text(
                !progress.error.empty() ? L"Export failed: " + hstring(progress.error)
                : progress.canceled ? L"Export canceled. No partial image was saved."
                : L"Image saved.");
            MovieCancelButton().Content(box_value(L"Close"));
            MovieCancelButton().IsEnabled(true);
        }
        else if (m_imageCancelRequested)
        {
            MovieStatusText().Text(L"Canceling...");
        }
        else if (progress.finalizing || progress.completedRows >= progress.totalRows)
        {
            MovieStatusText().Text(L"Finalizing PNG...");
        }
        else
        {
            MovieStatusText().Text(L"Rendering...");
        }
    }

    void MainWindow::HandleImageCancelClick()
    {
        if (!m_imageExporter) return;
        if (!m_imageExporter->Progress().finished)
        {
            m_imageCancelRequested = true;
            m_imageExporter->Cancel();
            MovieCancelButton().IsEnabled(false);
            MovieStatusText().Text(L"Canceling...");
        }
        else
        {
            const auto finalProgress = m_imageExporter->Progress();
            m_imageCancelRequested = false;
            m_imageExporter.reset();
            m_imagePreviewBitmap = nullptr;
            MoviePreviewImage().Source(nullptr);
            MovieProgressOverlay().Visibility(Visibility::Collapsed);
            ViewportLayout().Visibility(Visibility::Visible);
            SidebarBorder().Visibility(m_isSidebarVisible ? Visibility::Visible : Visibility::Collapsed);
            UpdateExportButtonsEnabled();
            if (!finalProgress.canceled && finalProgress.error.empty())
            {
                (m_imageExportJulia ? JuliaTimingText() : HudTimingText()).Text(
                    L"High-resolution image exported (" + to_hstring(m_imageExportWidth) + L"x" + to_hstring(m_imageExportHeight) + L").");
            }
            RenderFractal();
            if (m_juliaVisible) RenderJulia();
        }
    }

    void MainWindow::OnCopyCoordsClick(IInspectable const&, RoutedEventArgs const&)
    {
        CopyTextToClipboard(
            Mandelbrot::SerializeViewState(
                PresentationCamera(), m_theme, m_frequency, m_phaseOffset, m_invertColors, m_interiorColor, m_lighting, m_histogramEqualize),
            HudTimingText(),
            L"Coordinates copied to clipboard!");
    }
}
