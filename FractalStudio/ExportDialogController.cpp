#include "pch.h"
#include "ExportDialogController.h"
#include "AudioReactivity.h"
#include "AudioTrack.h"
#include "MainWindow.xaml.h"
#include "FramePresentation.h"
#include "PngMetadata.h"
#include "ViewportInteractionHelper.h"
#include "ViewState.h"
#include "ViewStateJson.h"

#include <winrt/Microsoft.UI.Text.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Windows.ApplicationModel.DataTransfer.h>
#include <winrt/Windows.Storage.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <exception>
#include <filesystem>
#include <iomanip>
#include <iterator>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string_view>

#pragma comment(lib, "uuid.lib")

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace winrt::Windows::Foundation;

namespace winrt::FractalStudio::implementation
{
    namespace
    {
        hstring FormatTenthsTimecode(uint64_t tenths)
        {
            std::wostringstream text;
            text << std::setfill(L'0') << std::setw(2) << (tenths / 36000) << L":"
                 << std::setw(2) << ((tenths / 600) % 60) << L":"
                 << std::setw(2) << ((tenths / 10) % 60) << L"."
                 << (tenths % 10);
            return hstring(text.str());
        }

        hstring FormatFootageTime(uint32_t frames, int fps)
        {
            const int safeFps = std::max(1, fps);
            return FormatTenthsTimecode(static_cast<uint64_t>(frames) * 10 / static_cast<uint64_t>(safeFps));
        }

        hstring FormatElapsedTime(double seconds)
        {
            return FormatTenthsTimecode(static_cast<uint64_t>(std::max(0.0, std::floor(seconds * 10.0 + 0.5))));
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

        std::wstring LowercaseExtension(const std::filesystem::path& path)
        {
            std::wstring ext = path.extension().wstring();
            for (wchar_t& ch : ext)
            {
                ch = static_cast<wchar_t>(std::towlower(ch));
            }
            return ext;
        }

        struct NumericInputTypography
        {
            Media::FontFamily fontFamily{ L"Consolas" };
            double fontSize{ 12.0 };
            DataTemplate headerTemplate{ nullptr };
        };

        NumericInputTypography ResolveNumericInputTypography()
        {
            NumericInputTypography typography;
            const auto app = Application::Current();
            const auto resources = app ? app.Resources() : nullptr;
            if (!resources) return typography;

            if (const auto familyObj = resources.TryLookup(box_value(L"NumericInputFontFamily")))
            {
                if (const auto family = familyObj.try_as<Media::FontFamily>())
                {
                    typography.fontFamily = family;
                }
            }
            if (const auto sizeObj = resources.TryLookup(box_value(L"NumericInputFontSize")))
            {
                const double size = unbox_value_or<double>(sizeObj, typography.fontSize);
                if (std::isfinite(size) && size > 0.0)
                {
                    typography.fontSize = size;
                }
            }
            if (const auto tmplObj = resources.TryLookup(box_value(L"ExportDialogFieldHeaderTemplate")))
            {
                typography.headerTemplate = tmplObj.try_as<DataTemplate>();
            }
            return typography;
        }

        template <typename TControl>
        void ApplyNumericInputTypography(TControl const& control, NumericInputTypography const& typography)
        {
            control.FontFamily(typography.fontFamily);
            control.FontSize(typography.fontSize);
            if (typography.headerTemplate)
            {
                control.HeaderTemplate(typography.headerTemplate);
            }
        }
    }

    ExportDialogController::ExportDialogController(MainWindow& window) noexcept
        : m_window(window)
    {
    }

    void ExportDialogController::Shutdown()
    {
        m_activeDialog = {};
        if (m_movieProgressTimer) m_movieProgressTimer.Stop();
        if (m_movieExporter) m_movieExporter->Stop();
        if (m_imageProgressTimer) m_imageProgressTimer.Stop();
        if (m_imageExporter) m_imageExporter->Stop();
    }

    void ExportDialogController::UpdateExportButtonsEnabled()
    {
        if (m_window.IsClosed()) return;
        const bool enabled = !IsBlockingExportActive() && !m_window.IsModalDialogOpen();
        if (m_window.ExportMovieButton()) m_window.ExportMovieButton().IsEnabled(enabled);
        if (m_window.ExportImageButton()) m_window.ExportImageButton().IsEnabled(enabled);
        if (m_window.PasteConfigMenuItem()) m_window.PasteConfigMenuItem().IsEnabled(enabled);
        if (m_window.ImportConfigMenuItem()) m_window.ImportConfigMenuItem().IsEnabled(enabled);
        if (m_window.SaveBookmarkButton()) m_window.SaveBookmarkButton().IsEnabled(enabled);
        if (m_window.ManageBookmarksButton()) m_window.ManageBookmarksButton().IsEnabled(enabled);
        if (m_window.SavePaletteButton()) m_window.SavePaletteButton().IsEnabled(enabled);
        if (m_window.ManagePalettesButton()) m_window.ManagePalettesButton().IsEnabled(enabled);
        if (m_window.ImportPaletteButton()) m_window.ImportPaletteButton().IsEnabled(enabled);
        m_window.UpdateNavigationHistoryButtons();
    }

    void ExportDialogController::SyncActiveDialogTheme()
    {
        if (m_window.IsClosed()) return;
        if (auto dialog = m_activeDialog.get())
        {
            auto root = m_window.WindowRoot();
            dialog.RequestedTheme(
                m_window.IsHighContrast()
                    ? ElementTheme::Default
                    : (root ? root.ActualTheme() : ElementTheme::Default));
        }
    }

    ExportDialogController::ThemedDialog ExportDialogController::CreateThemedDialog(
        wchar_t const* title,
        UIElement const& content)
    {
        auto root = m_window.WindowRoot();
        ContentDialog dialog;
        dialog.XamlRoot(root.XamlRoot());
        dialog.RequestedTheme(m_window.IsHighContrast() ? ElementTheme::Default : root.ActualTheme());
        dialog.Title(box_value(title));
        dialog.Content(content);
        dialog.PrimaryButtonText(L"Choose File...");
        dialog.CloseButtonText(L"Cancel");
        m_activeDialog = make_weak(dialog);

        auto themeRevoker = root.ActualThemeChanged(
            winrt::auto_revoke,
            [weakWin = m_window.GetWeak()](auto&&, auto&&)
            {
                if (auto win = weakWin.get(); win && !win->IsClosed())
                {
                    win->Export().SyncActiveDialogTheme();
                }
            });

        return ThemedDialog{ std::move(dialog), std::move(themeRevoker) };
    }

    std::optional<std::wstring> ExportDialogController::ShowSaveFileDialog(
        HWND hwnd,
        wchar_t const* filterName,
        wchar_t const* filterSpec,
        wchar_t const* defaultExt,
        std::wstring const& suggestedName,
        wchar_t const* dialogTitle)
    {
        com_ptr<IFileSaveDialog> picker;
        check_hresult(CoCreateInstance(
            CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IFileSaveDialog), picker.put_void()));
        const COMDLG_FILTERSPEC filter{ filterName, filterSpec };
        check_hresult(picker->SetFileTypes(1, &filter));
        check_hresult(picker->SetDefaultExtension(defaultExt));
        check_hresult(picker->SetFileName(suggestedName.c_str()));
        check_hresult(picker->SetTitle(dialogTitle));

        FILEOPENDIALOGOPTIONS options{};
        check_hresult(picker->GetOptions(&options));
        check_hresult(picker->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_STRICTFILETYPES | FOS_OVERWRITEPROMPT));

        const HRESULT choice = picker->Show(hwnd);
        if (choice == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return std::nullopt;
        check_hresult(choice);

        com_ptr<IShellItem> file;
        check_hresult(picker->GetResult(file.put()));
        PWSTR rawPath{};
        check_hresult(file->GetDisplayName(SIGDN_FILESYSPATH, &rawPath));
        std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> path(rawPath, CoTaskMemFree);
        return std::wstring(path.get());
    }

    std::optional<std::wstring> ExportDialogController::ShowOpenFileDialog(
        HWND hwnd,
        std::span<const COMDLG_FILTERSPEC> filters,
        wchar_t const* dialogTitle)
    {
        com_ptr<IFileOpenDialog> picker;
        check_hresult(CoCreateInstance(
            CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IFileOpenDialog), picker.put_void()));
        if (!filters.empty())
        {
            check_hresult(picker->SetFileTypes(static_cast<UINT>(filters.size()), filters.data()));
        }
        check_hresult(picker->SetTitle(dialogTitle));

        FILEOPENDIALOGOPTIONS options{};
        check_hresult(picker->GetOptions(&options));
        check_hresult(picker->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST));

        const HRESULT choice = picker->Show(hwnd);
        if (choice == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return std::nullopt;
        check_hresult(choice);

        com_ptr<IShellItem> file;
        check_hresult(picker->GetResult(file.put()));
        PWSTR rawPath{};
        check_hresult(file->GetDisplayName(SIGDN_FILESYSPATH, &rawPath));
        std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> path(rawPath, CoTaskMemFree);
        return std::wstring(path.get());
    }

    std::optional<std::wstring> ExportDialogController::ShowOpenConfigDialog(
        HWND hwnd,
        wchar_t const* dialogTitle)
    {
        const COMDLG_FILTERSPEC filters[]{
            { L"Fractal Config or PNG (*.json;*.png)", L"*.json;*.png" },
            { L"PNG Image (*.png)", L"*.png" },
            { L"JSON Config (*.json)", L"*.json" }
        };
        return ShowOpenFileDialog(hwnd, filters, dialogTitle);
    }

    void ExportDialogController::BeginBlockingExportOverlay(
        wchar_t const* title,
        wchar_t const* previewAutoName,
        wchar_t const* previewPrompt,
        wchar_t const* progressAutoName)
    {
        m_window.Audio().PauseForExport();
        m_previewBitmap = nullptr;
        m_window.ViewportLayout().Visibility(Visibility::Collapsed);
        m_window.SidebarBorder().Visibility(Visibility::Collapsed);
        m_window.ExportOverlayTitleText().Text(title);
        m_window.MoviePreviewImage().Source(nullptr);
        Automation::AutomationProperties::SetName(m_window.MoviePreviewImage(), previewAutoName);
        m_window.MoviePreviewText().Text(previewPrompt);
        m_window.MovieCancelButton().Content(box_value(L"Cancel Export"));
        m_window.MovieCancelButton().IsEnabled(true);
        m_window.MovieElapsedText().Text(L"Elapsed time: 00:00:00.0");
        m_window.MovieStatusText().Text(L"Rendering...");
        m_window.MovieProgressBar().Value(0);
        Automation::AutomationProperties::SetName(m_window.MovieProgressBar(), progressAutoName);
        m_window.MovieProgressOverlay().Visibility(Visibility::Visible);
        m_window.MovieCancelButton().Focus(FocusState::Programmatic);
    }

    void ExportDialogController::EndBlockingExportOverlay(bool resumeRendering)
    {
        m_previewBitmap = nullptr;
        m_window.MoviePreviewImage().Source(nullptr);
        m_window.MovieProgressOverlay().Visibility(Visibility::Collapsed);
        m_window.ViewportLayout().Visibility(Visibility::Visible);
        m_window.SidebarBorder().Visibility(m_window.IsSidebarVisible() ? Visibility::Visible : Visibility::Collapsed);
        UpdateExportButtonsEnabled();
        if (resumeRendering)
        {
            m_window.RenderFractal();
            if (m_window.Julia().IsVisible()) m_window.Julia().Render();
        }
        m_window.Audio().ResumeAfterExport();
    }

    bool ExportDialogController::UploadPreviewPixels(int width, int height, const std::vector<uint32_t>& pixels)
    {
        if (width <= 0 || height <= 0 ||
            pixels.size() != static_cast<size_t>(width) * static_cast<size_t>(height))
        {
            return false;
        }
        try
        {
            if (!m_previewBitmap ||
                m_previewBitmap.PixelWidth() != width ||
                m_previewBitmap.PixelHeight() != height)
            {
                m_previewBitmap = Media::Imaging::WriteableBitmap(width, height);
                m_window.MoviePreviewImage().Source(m_previewBitmap);
            }
            return UploadPixelsToWriteableBitmap(m_previewBitmap, pixels);
        }
        catch (...)
        {
            return false;
        }
    }

    IAsyncAction ExportDialogController::ExportViewportAsync(bool julia)
    {
        const bool hasSource = julia
            ? (m_window.Julia().Bitmap() && m_window.Julia().HasFrame())
            : (m_window.MainBitmap() && m_window.HasPresentation());
        if (m_window.IsClosed() || IsBlockingExportActive() || m_window.IsModalDialogOpen() || !hasSource)
        {
            co_return;
        }

        auto lifetime = m_window.GetStrong();
        m_imageExporting = true;
        UpdateExportButtonsEnabled();
        auto stateGuard = MakeScopeExit([this]()
        {
            m_activeDialog = {};
            m_imageExporting = false;
            UpdateExportButtonsEnabled();
        });

        try
        {
            // Snapshot viewport pixels and camera state before the first suspension so
            // animations or window resizes cannot invalidate the captured view.
            const auto view = julia ? m_window.Julia().SnapshotBaseConfig(true) : m_window.PresentationCamera();
            const auto frame = julia ? m_window.Julia().DisplayedConfig() : m_window.DisplayedConfig();
            const auto bitmap = julia ? m_window.Julia().Bitmap() : m_window.MainBitmap();
            const auto viewportBytes = ReadWriteableBitmapSnapshot(bitmap, frame, view);

            Fractal::ImagePlan plan;
            plan.view = view;
            plan.palette = m_window.Palette().SnapshotSettings();
            plan.useGpu = true;
            if (m_window.AutoScaleIterations())
            {
                plan.view.maxIterations = Fractal::FractalEngine::RecommendMaxIterations(
                    plan.view.zoom, plan.view.fractalType, m_window.BaseIterations());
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
            for (const auto& item : Fractal::ImageResolutions)
            {
                resolution.Items().Append(box_value(item.label));
            }
            resolution.Items().Append(box_value(L"Custom resolution..."));
            constexpr int kPresetOffset = 1;
            const int customIndex = kPresetOffset + static_cast<int>(Fractal::ImageResolutions.size());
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

            const auto numericTypography = ResolveNumericInputTypography();

            NumberBox customWidth;
            customWidth.Header(box_value(L"Width (px)"));
            ApplyNumericInputTypography(customWidth, numericTypography);
            customWidth.Minimum(1);
            customWidth.Maximum(Fractal::MaxStillImageDimension);
            customWidth.Value(Fractal::DefaultStillImageWidth);
            customWidth.SmallChange(64);
            customWidth.SpinButtonPlacementMode(NumberBoxSpinButtonPlacementMode::Inline);
            Grid::SetColumn(customWidth, 0);
            customGrid.Children().Append(customWidth);

            NumberBox customHeight;
            customHeight.Header(box_value(L"Height (px)"));
            ApplyNumericInputTypography(customHeight, numericTypography);
            customHeight.Minimum(1);
            customHeight.Maximum(Fractal::MaxStillImageDimension);
            customHeight.Value(Fractal::DefaultStillImageHeight);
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
                    const auto& preset = Fractal::ImageResolutions[static_cast<size_t>(idx - kPresetOffset)];
                    w = preset.width;
                    h = preset.height;
                }
                else if (isCustom)
                {
                    w = std::isfinite(wCtrl.Value())
                        ? std::clamp(static_cast<int>(std::floor(wCtrl.Value())), 1, Fractal::MaxStillImageDimension)
                        : Fractal::DefaultStillImageWidth;
                    h = std::isfinite(hCtrl.Value())
                        ? std::clamp(static_cast<int>(std::floor(hCtrl.Value())), 1, Fractal::MaxStillImageDimension)
                        : Fractal::DefaultStillImageHeight;
                }

                const uint64_t pixels = static_cast<uint64_t>(std::max(1, w)) * static_cast<uint64_t>(std::max(1, h));
                const double mp = static_cast<double>(pixels) / 1e6;
                std::wostringstream summary;
                summary << L"Output: " << w << L" x " << h << L" (" << std::fixed << std::setprecision(1) << mp << L" MP)";
                if (idx == 0)
                {
                    summary << L" \u2014 instant snapshot of the current viewport.";
                }
                else if (pixels > Fractal::MaxStillImagePixels)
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

            auto themed = CreateThemedDialog(julia ? L"Export Julia Image (PNG)" : L"Export Image (PNG)", scroller);

            bool useViewportSnapshot = false;
            std::wstring fileSuffix = L"4K";

            auto clickRevoker = themed.dialog.PrimaryButtonClick(
                winrt::auto_revoke,
                [&](auto&&, ContentDialogButtonClickEventArgs const& args)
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
                            const auto& preset = Fractal::ImageResolutions[static_cast<size_t>(idx - kPresetOffset)];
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
                            if (!std::isfinite(wVal) || wVal < 1.0 || wVal > Fractal::MaxStillImageDimension || wVal != std::floor(wVal))
                                throw std::invalid_argument("Enter a whole pixel width between 1 and 16384.");
                            if (!std::isfinite(hVal) || hVal < 1.0 || hVal > Fractal::MaxStillImageDimension || hVal != std::floor(hVal))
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

            const auto dialogResult = co_await themed.dialog.ShowAsync();
            clickRevoker.revoke();

            if (dialogResult == ContentDialogResult::Primary && !m_window.IsClosed())
            {
                const HWND hwnd = m_window.RequireWindowHandle();
                const auto& desc = Fractal::GetFractalDescriptor(frame.fractalType);
                const std::wstring baseName = julia
                    ? SanitizeFileBaseName(desc.juliaDisplayName ? std::wstring(desc.juliaDisplayName) : std::wstring(L"Julia Set"))
                    : SanitizeFileBaseName(Fractal::GetFractalTypeName(frame.fractalType));
                const std::wstring suggestedName = baseName + L"_" + fileSuffix + L".png";

                const auto selectedPath = ShowSaveFileDialog(
                    hwnd,
                    L"PNG Image (*.png)",
                    L"*.png",
                    L"png",
                    suggestedName,
                    julia ? L"Save Julia Image" : L"Save Fractal Image");

                if (selectedPath && !m_window.IsClosed())
                {
                    if (useViewportSnapshot)
                    {
                        const size_t pixelCount = static_cast<size_t>(view.width) * static_cast<size_t>(view.height);
                        if (viewportBytes.size() != pixelCount * sizeof(uint32_t))
                        {
                            throw std::runtime_error("Viewport pixel buffer size mismatch.");
                        }
                        std::vector<uint32_t> alignedPixels(pixelCount);
                        std::memcpy(alignedPixels.data(), viewportBytes.data(), viewportBytes.size());

                        Fractal::ViewState snapState{};
                        snapState.config = view;
                        snapState.config.maxIterations = frame.maxIterations;
                        snapState.palette = plan.palette;
                        const std::string metadataJson = Fractal::SerializeViewStateUtf8(snapState);

                        std::exception_ptr writeError;
                        {
                            winrt::apartment_context uiThread;
                            const int snapW = view.width;
                            const int snapH = view.height;
                            const std::wstring destPath = *selectedPath;
                            co_await winrt::resume_background();
                            try
                            {
                                Fractal::WritePngFile(destPath, snapW, snapH, alignedPixels.data(), metadataJson);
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
                        if (!m_window.IsClosed())
                        {
                            (julia ? m_window.JuliaTimingText() : m_window.HudTimingText()).Text(L"Viewport image exported.");
                        }
                    }
                    else
                    {
                        const int exportWidth = plan.width;
                        const int exportHeight = plan.height;
                        auto exporter = std::make_unique<Fractal::ImageExporter>(std::move(plan), *selectedPath);

                        if (m_window.Zoom().IsAnimating()) m_window.Zoom().Stop(false);
                        m_window.Julia().StopTravel(false);
                        m_window.Palette().StopAnimationAndUncheck();
                        m_window.CancelMainRender();
                        m_window.Julia().CancelRender();

                        bool overlayStarted = false;
                        auto rollbackGuard = MakeScopeExit([&]
                        {
                            if (m_imageProgressTimer) m_imageProgressTimer.Stop();
                            if (m_imageExporter)
                            {
                                m_imageExporter->Stop();
                                m_imageExporter.reset();
                            }
                            if (overlayStarted && !m_window.IsClosed())
                            {
                                EndBlockingExportOverlay(true);
                            }
                        });

                        m_imageExportWidth = exportWidth;
                        m_imageExportHeight = exportHeight;
                        m_imageExportJulia = julia;
                        m_imageCancelRequested = false;
                        m_imageExporter = std::move(exporter);

                        overlayStarted = true;
                        BeginBlockingExportOverlay(
                            julia ? L"Exporting High-Resolution Julia Image" : L"Exporting High-Resolution Image",
                            L"Progressive image preview",
                            L"Rendering horizontal bands. Progressive preview updates as bands complete.",
                            L"Image export progress");

                        if (!m_imageProgressTimer)
                        {
                            m_imageProgressTimer = DispatcherTimer();
                            m_imageProgressTimer.Interval(std::chrono::milliseconds(100));
                            auto weak = m_window.GetWeak();
                            m_imageProgressTimer.Tick([weak](auto&&, auto&&)
                            {
                                if (auto window = weak.get(); window && !window->IsClosed())
                                {
                                    window->Export().UpdateImageProgress();
                                }
                            });
                        }
                        m_imageProgressTimer.Start();
                        UpdateImageProgress();
                        rollbackGuard.active = false;
                    }
                }
            }
        }
        catch (const winrt::hresult_error& error)
        {
            if (!m_window.IsClosed())
            {
                (julia ? m_window.JuliaTimingText() : m_window.HudTimingText()).Text(
                    L"Image export failed: " + error.message());
            }
        }
        catch (const std::exception& error)
        {
            if (!m_window.IsClosed())
            {
                (julia ? m_window.JuliaTimingText() : m_window.HudTimingText()).Text(
                    L"Image export failed: " + to_hstring(error.what()));
            }
        }
        catch (...)
        {
            if (!m_window.IsClosed())
            {
                (julia ? m_window.JuliaTimingText() : m_window.HudTimingText()).Text(
                    L"Image export failed due to an unexpected error.");
            }
        }
    }

    IAsyncAction ExportDialogController::ExportMovieAsync()
    {
        if (m_window.IsClosed() || IsBlockingExportActive() || m_window.IsModalDialogOpen() || !m_window.HasPresentation())
        {
            co_return;
        }

        auto lifetime = m_window.GetStrong();
        m_movieSetup = true;
        UpdateExportButtonsEnabled();
        auto stateGuard = MakeScopeExit([this]()
        {
            m_activeDialog = {};
            m_movieSetup = false;
            if (!m_window.IsClosed())
            {
                UpdateExportButtonsEnabled();
                if (!IsBlockingExportActive())
                {
                    m_window.RenderFractal();
                    if (m_window.Julia().IsVisible()) m_window.Julia().Render();
                }
            }
        });

        try
        {
            Fractal::MoviePlan plan;
            plan.start = m_window.PresentationCamera();
            plan.palette = m_window.Palette().SnapshotSettings();

            const auto targetXText = m_window.TargetXTextBox().Text();
            const auto targetYText = m_window.TargetYTextBox().Text();
            const auto exactX = m_window.Zoom().TargetX();
            const auto exactY = m_window.Zoom().TargetY();
            const bool exactXText = targetXText == m_window.Zoom().TargetXText();
            const bool exactYText = targetYText == m_window.Zoom().TargetYText();
            const bool liveCycleActive = m_window.AnimateToggle().IsChecked().GetBoolean();

            if (m_window.Zoom().IsAnimating()) m_window.Zoom().Stop(false);
            m_window.Julia().StopTravel(false);
            m_window.Palette().StopAnimationAndUncheck();

            StackPanel settings;
            settings.Spacing(10);

            TextBlock help;
            help.Text(L"Starts from the current view and zooms to a fixed target or automatically follows detailed regions. High-quality MP4 output supports 8K and can produce large files.");
            help.TextWrapping(TextWrapping::Wrap);
            settings.Children().Append(help);

            ComboBox resolution;
            resolution.Header(box_value(L"Resolution"));
            resolution.HorizontalAlignment(HorizontalAlignment::Stretch);
            for (const auto& item : Fractal::MovieResolutions) resolution.Items().Append(box_value(item.label));
            resolution.SelectedIndex(1);
            settings.Children().Append(resolution);

            ComboBox fps;
            fps.Header(box_value(L"Frames per second"));
            fps.HorizontalAlignment(HorizontalAlignment::Stretch);
            for (auto value : Fractal::MovieFrameRates) fps.Items().Append(box_value(to_hstring(value)));
            fps.SelectedIndex(2);
            settings.Children().Append(fps);

            ComboBox codec;
            codec.Header(box_value(L"Video codec"));
            codec.HorizontalAlignment(HorizontalAlignment::Stretch);
            for (const auto& item : Fractal::MovieCodecs) codec.Items().Append(box_value(item.label));
            codec.SelectedIndex(0);
            settings.Children().Append(codec);

            const auto numericTypography = ResolveNumericInputTypography();

            NumberBox duration;
            duration.Header(box_value(L"Duration (seconds)"));
            ApplyNumericInputTypography(duration, numericTypography);
            duration.Minimum(1);
            duration.Maximum(3600);
            duration.Value(30);
            duration.SmallChange(1);
            duration.SpinButtonPlacementMode(NumberBoxSpinButtonPlacementMode::Inline);
            settings.Children().Append(duration);

            ComboBox direction;
            direction.Header(box_value(L"Zoom direction"));
            direction.HorizontalAlignment(HorizontalAlignment::Stretch);
            direction.Items().Append(box_value(L"Zoom in"));
            direction.Items().Append(box_value(L"Zoom out"));
            direction.SelectedIndex(m_window.Zoom().IsZoomInDirection() ? 0 : 1);
            settings.Children().Append(direction);

            Slider zoomSpeed;
            zoomSpeed.Minimum(Fractal::MinMovieZoomSpeed);
            zoomSpeed.Maximum(Fractal::MaxMovieZoomSpeed);
            zoomSpeed.StepFrequency(0.1);
            zoomSpeed.Value(std::clamp(m_window.Zoom().ZoomSpeed(), Fractal::MinMovieZoomSpeed, Fractal::MaxMovieZoomSpeed));
            settings.Children().Append(zoomSpeed);

            TextBlock zoomSummary;
            zoomSummary.TextWrapping(TextWrapping::Wrap);
            settings.Children().Append(zoomSummary);

            CheckBox autoTarget;
            autoTarget.Content(box_value(L"Auto-Pick Target (zoom in)"));
            const bool automatic = m_window.Zoom().IsAutoPickTarget() && m_window.Zoom().IsZoomInDirection() && !plan.start.juliaSet;
            autoTarget.IsChecked(automatic);
            settings.Children().Append(autoTarget);

            TextBlock autoHelp;
            autoHelp.Text(L"Choose new detailed targets automatically as the zoom reaches uniform areas.");
            autoHelp.TextWrapping(TextWrapping::Wrap);
            settings.Children().Append(autoHelp);

            TextBox targetX;
            targetX.Header(box_value(L"Target center X"));
            ApplyNumericInputTypography(targetX, numericTypography);
            targetX.Text(targetXText);
            settings.Children().Append(targetX);

            TextBox targetY;
            targetY.Header(box_value(L"Target center Y"));
            ApplyNumericInputTypography(targetY, numericTypography);
            targetY.Text(targetYText);
            settings.Children().Append(targetY);

            const double startZoom = plan.start.zoom;
            const bool isJulia = plan.start.juliaSet;
            // Capture dialog controls weakly so event subscriptions never create COM reference cycles.
            const auto updateZoomAndTargets = [
                weakDuration = make_weak(duration),
                weakDirection = make_weak(direction),
                weakZoomSpeed = make_weak(zoomSpeed),
                weakZoomSummary = make_weak(zoomSummary),
                weakAutoTarget = make_weak(autoTarget),
                weakTargetX = make_weak(targetX),
                weakTargetY = make_weak(targetY),
                startZoom, isJulia]()
            {
                auto durationCtrl = weakDuration.get();
                auto directionCtrl = weakDirection.get();
                auto zoomSpeedCtrl = weakZoomSpeed.get();
                auto zoomSummaryCtrl = weakZoomSummary.get();
                auto autoTargetCtrl = weakAutoTarget.get();
                auto targetXCtrl = weakTargetX.get();
                auto targetYCtrl = weakTargetY.get();
                if (!durationCtrl || !directionCtrl || !zoomSpeedCtrl || !zoomSummaryCtrl ||
                    !autoTargetCtrl || !targetXCtrl || !targetYCtrl)
                {
                    return;
                }

                const bool zoomIn = directionCtrl.SelectedIndex() == 0;
                const double speed = std::clamp(std::round(zoomSpeedCtrl.Value() * 10.0) / 10.0,
                    Fractal::MinMovieZoomSpeed, Fractal::MaxMovieZoomSpeed);
                std::wostringstream speedHeader;
                speedHeader << L"Zoom speed (" << std::fixed << std::setprecision(1) << speed << L"x)";
                zoomSpeedCtrl.Header(box_value(speedHeader.str()));
                const int secs = std::isfinite(durationCtrl.Value())
                    ? std::clamp(static_cast<int>(std::floor(durationCtrl.Value())), 1, 3600) : 30;
                const double previewEndZoom = Fractal::MoviePlan::EndZoomForSpeed(startZoom, zoomIn, speed, secs);
                zoomSummaryCtrl.Text(hstring(L"Zoom range: ") + FormatZoom(startZoom) + L" \u2192 " + FormatZoom(previewEndZoom));
                const bool canAutoTarget = zoomIn && !isJulia;
                if (!canAutoTarget && autoTargetCtrl.IsChecked().GetBoolean()) autoTargetCtrl.IsChecked(false);
                autoTargetCtrl.IsEnabled(canAutoTarget);
                const bool manual = !canAutoTarget || !autoTargetCtrl.IsChecked().GetBoolean();
                targetXCtrl.IsEnabled(manual);
                targetYCtrl.IsEnabled(manual);
            };
            updateZoomAndTargets();
            duration.ValueChanged([updateZoomAndTargets](auto&&, auto&&) { updateZoomAndTargets(); });
            direction.SelectionChanged([updateZoomAndTargets](auto&&, auto&&) { updateZoomAndTargets(); });
            zoomSpeed.ValueChanged([updateZoomAndTargets](auto&&, auto&&) { updateZoomAndTargets(); });
            autoTarget.Checked([updateZoomAndTargets](auto&&, auto&&) { updateZoomAndTargets(); });
            autoTarget.Unchecked([updateZoomAndTargets](auto&&, auto&&) { updateZoomAndTargets(); });

            Slider cycleSpeed;
            cycleSpeed.Minimum(-2.0);
            cycleSpeed.Maximum(2.0);
            cycleSpeed.StepFrequency(0.05);
            cycleSpeed.Value(liveCycleActive ? 0.20 : 0.0);
            const auto updateCycleHeader = [weakCycle = make_weak(cycleSpeed)]()
            {
                auto ctrl = weakCycle.get();
                if (!ctrl) return;
                const double val = std::round(ctrl.Value() * 20.0) / 20.0;
                std::wostringstream header;
                header << L"Palette flow speed (";
                if (std::abs(val) < 1e-6)
                {
                    header << L"static";
                }
                else
                {
                    header << std::fixed << std::setprecision(2) << (val > 0.0 ? L"+" : L"") << val << L" cycles/s";
                }
                header << L")";
                ctrl.Header(box_value(header.str()));
            };
            updateCycleHeader();
            cycleSpeed.ValueChanged([updateCycleHeader](auto&&, auto&&) { updateCycleHeader(); });
            settings.Children().Append(cycleSpeed);

            CheckBox motion;
            motion.Content(box_value(L"Smooth motion between frames"));
            motion.IsChecked(true);
            settings.Children().Append(motion);

            // Optional Audio Soundtrack & Offline Reactivity
            struct AudioExportDialogState
            {
                std::wstring path;
                double probedDurationSeconds{ 0.0 };
            };
            auto audioState = std::make_shared<AudioExportDialogState>();

            MenuFlyoutSeparator audioSeparator;
            settings.Children().Append(audioSeparator);

            TextBlock audioHeader;
            audioHeader.Text(L"Audio Soundtrack & Reactivity (Optional)");
            audioHeader.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());
            settings.Children().Append(audioHeader);

            TextBlock audioFileText;
            audioFileText.Text(L"Soundtrack: None (silent)");
            audioFileText.TextWrapping(TextWrapping::Wrap);
            audioFileText.FontSize(12);
            settings.Children().Append(audioFileText);

            Grid audioButtonRow;
            audioButtonRow.ColumnSpacing(8);
            ColumnDefinition colChoose;
            colChoose.Width(GridLength{ 1.0, GridUnitType::Star });
            ColumnDefinition colClear;
            colClear.Width(GridLength{ 0.0, GridUnitType::Auto });
            audioButtonRow.ColumnDefinitions().Append(colChoose);
            audioButtonRow.ColumnDefinitions().Append(colClear);

            Button chooseAudioBtn;
            chooseAudioBtn.Content(box_value(L"Choose Audio..."));
            chooseAudioBtn.HorizontalAlignment(HorizontalAlignment::Stretch);
            Grid::SetColumn(chooseAudioBtn, 0);
            audioButtonRow.Children().Append(chooseAudioBtn);

            Button clearAudioBtn;
            clearAudioBtn.Content(box_value(L"Clear"));
            clearAudioBtn.IsEnabled(false);
            Grid::SetColumn(clearAudioBtn, 1);
            audioButtonRow.Children().Append(clearAudioBtn);
            settings.Children().Append(audioButtonRow);

            TextBlock audioDurationText;
            audioDurationText.Visibility(Visibility::Collapsed);
            audioDurationText.TextWrapping(TextWrapping::Wrap);
            audioDurationText.FontSize(12);
            settings.Children().Append(audioDurationText);

            Button matchDurationBtn;
            matchDurationBtn.Content(box_value(L"Match Track Duration"));
            matchDurationBtn.HorizontalAlignment(HorizontalAlignment::Stretch);
            matchDurationBtn.Visibility(Visibility::Collapsed);
            settings.Children().Append(matchDurationBtn);

            StackPanel audioOptionsPanel;
            audioOptionsPanel.Spacing(8);
            audioOptionsPanel.Visibility(Visibility::Collapsed);

            NumberBox audioOffset;
            audioOffset.Header(box_value(L"Audio start offset (seconds)"));
            ApplyNumericInputTypography(audioOffset, numericTypography);
            audioOffset.Minimum(0);
            audioOffset.Maximum(36000);
            audioOffset.Value(0);
            audioOffset.SmallChange(1);
            audioOffset.SpinButtonPlacementMode(NumberBoxSpinButtonPlacementMode::Inline);
            audioOptionsPanel.Children().Append(audioOffset);

            CheckBox audioReactCheck;
            audioReactCheck.Content(box_value(L"Drive visual reactivity from soundtrack"));
            audioReactCheck.IsChecked(true);
            audioOptionsPanel.Children().Append(audioReactCheck);

            ComboBox audioPresetCombo;
            audioPresetCombo.Header(box_value(L"Reactivity preset"));
            audioPresetCombo.HorizontalAlignment(HorizontalAlignment::Stretch);
            for (const auto preset : Fractal::GetAllAudioReactivityPresets())
            {
                audioPresetCombo.Items().Append(box_value(Fractal::GetAudioPresetName(preset)));
            }
            const auto liveAudioSettings = m_window.Audio().Settings();
            audioPresetCombo.SelectedIndex(static_cast<int>(liveAudioSettings.preset));
            audioOptionsPanel.Children().Append(audioPresetCombo);

            CheckBox audioMuxCheck;
            audioMuxCheck.Content(box_value(L"Include audio track in MP4 (AAC 192 kbps)"));
            audioMuxCheck.IsChecked(true);
            audioOptionsPanel.Children().Append(audioMuxCheck);

            settings.Children().Append(audioOptionsPanel);

            const auto updateAudioPresetEnabled = [weakReact = make_weak(audioReactCheck), weakPreset = make_weak(audioPresetCombo)]()
            {
                auto r = weakReact.get();
                auto p = weakPreset.get();
                if (r && p) p.IsEnabled(r.IsChecked().GetBoolean());
            };
            audioReactCheck.Checked([updateAudioPresetEnabled](auto&&, auto&&) { updateAudioPresetEnabled(); });
            audioReactCheck.Unchecked([updateAudioPresetEnabled](auto&&, auto&&) { updateAudioPresetEnabled(); });

            chooseAudioBtn.Click([
                audioState,
                weakWin = m_window.GetWeak(),
                weakFileText = make_weak(audioFileText),
                weakClear = make_weak(clearAudioBtn),
                weakDurText = make_weak(audioDurationText),
                weakMatch = make_weak(matchDurationBtn),
                weakPanel = make_weak(audioOptionsPanel)](auto&&, auto&&)
            {
                auto win = weakWin.get();
                if (!win || win->IsClosed()) return;
                static constexpr COMDLG_FILTERSPEC kAudioFilters[] = {
                    { L"Audio & Media Files (*.mp3;*.wav;*.m4a;*.aac;*.flac;*.wma;*.mp4)", L"*.mp3;*.wav;*.m4a;*.aac;*.flac;*.wma;*.mp4" },
                    { L"All Files (*.*)", L"*.*" }
                };
                const auto picked = ShowOpenFileDialog(win->RequireWindowHandle(), kAudioFilters, L"Choose Audio Soundtrack");
                if (!picked || picked->empty()) return;

                audioState->path = *picked;
                audioState->probedDurationSeconds = 0.0;
                std::wstring durLabel;
                try
                {
                    const double secs = Fractal::ProbeAudioTrackDuration(*picked);
                    if (std::isfinite(secs) && secs > 0.0)
                    {
                        audioState->probedDurationSeconds = secs;
                        durLabel = L"Track length: " + std::wstring(FormatElapsedTime(secs).c_str());
                    }
                }
                catch (...)
                {
                    durLabel = L"Track length could not be probed; set movie duration manually.";
                }

                if (auto ft = weakFileText.get())
                {
                    const std::wstring name = std::filesystem::path(*picked).filename().wstring();
                    ft.Text(L"Soundtrack: " + hstring(name.empty() ? *picked : name));
                }
                if (auto clr = weakClear.get()) clr.IsEnabled(true);
                if (auto dt = weakDurText.get())
                {
                    dt.Text(durLabel);
                    dt.Visibility(durLabel.empty() ? Visibility::Collapsed : Visibility::Visible);
                }
                if (auto mb = weakMatch.get())
                {
                    const bool hasDur = audioState->probedDurationSeconds > 0.0;
                    mb.Visibility(hasDur ? Visibility::Visible : Visibility::Collapsed);
                    mb.IsEnabled(hasDur);
                }
                if (auto pnl = weakPanel.get()) pnl.Visibility(Visibility::Visible);
            });

            clearAudioBtn.Click([
                audioState,
                weakFileText = make_weak(audioFileText),
                weakClear = make_weak(clearAudioBtn),
                weakDurText = make_weak(audioDurationText),
                weakMatch = make_weak(matchDurationBtn),
                weakPanel = make_weak(audioOptionsPanel)](auto&&, auto&&)
            {
                audioState->path.clear();
                audioState->probedDurationSeconds = 0.0;
                if (auto ft = weakFileText.get()) ft.Text(L"Soundtrack: None (silent)");
                if (auto clr = weakClear.get()) clr.IsEnabled(false);
                if (auto dt = weakDurText.get())
                {
                    dt.Text(L"");
                    dt.Visibility(Visibility::Collapsed);
                }
                if (auto mb = weakMatch.get()) mb.Visibility(Visibility::Collapsed);
                if (auto pnl = weakPanel.get()) pnl.Visibility(Visibility::Collapsed);
            });

            matchDurationBtn.Click([
                audioState,
                weakOffset = make_weak(audioOffset),
                weakDuration = make_weak(duration)](auto&&, auto&&)
            {
                auto dur = weakDuration.get();
                if (!dur || audioState->probedDurationSeconds <= 0.0) return;
                double off = 0.0;
                if (auto o = weakOffset.get(); o && std::isfinite(o.Value()))
                {
                    off = std::max(0.0, o.Value());
                }
                const double remaining = std::max(1.0, std::ceil(audioState->probedDurationSeconds - off));
                dur.Value(std::clamp(remaining, 1.0, 3600.0));
            });

            TextBlock errorText;
            errorText.TextWrapping(TextWrapping::Wrap);
            settings.Children().Append(errorText);

            ScrollViewer scroller;
            scroller.Content(settings);
            scroller.MaxHeight(510);

            auto themed = CreateThemedDialog(L"Export Zoom Movie", scroller);

            const bool autoIterations = m_window.AutoScaleIterations();
            const int baseIterations = m_window.BaseIterations();

            auto clickRevoker = themed.dialog.PrimaryButtonClick(
                winrt::auto_revoke,
                [&](auto&&, ContentDialogButtonClickEventArgs const& args)
                {
                    try
                    {
                        const int resIdx = resolution.SelectedIndex();
                        const int fpsIdx = fps.SelectedIndex();
                        const int codecIdx = codec.SelectedIndex();
                        if (resIdx < 0 || static_cast<size_t>(resIdx) >= Fractal::MovieResolutions.size() ||
                            fpsIdx < 0 || static_cast<size_t>(fpsIdx) >= Fractal::MovieFrameRates.size() ||
                            codecIdx < 0 || static_cast<size_t>(codecIdx) >= Fractal::MovieCodecs.size())
                            throw std::invalid_argument("Select a valid resolution, frame rate, and codec.");
                        plan.width = Fractal::MovieResolutions[static_cast<size_t>(resIdx)].width;
                        plan.height = Fractal::MovieResolutions[static_cast<size_t>(resIdx)].height;
                        plan.fps = Fractal::MovieFrameRates[static_cast<size_t>(fpsIdx)];
                        plan.codec = Fractal::MovieCodecs[static_cast<size_t>(codecIdx)].codec;
                        if (!std::isfinite(duration.Value()) || duration.Value() < 1 || duration.Value() > 3600 ||
                            duration.Value() != std::floor(duration.Value()))
                            throw std::invalid_argument("Enter a whole number of seconds.");
                        plan.seconds = static_cast<int>(duration.Value());
                        const bool zoomIn = direction.SelectedIndex() == 0;
                        const double speed = std::clamp(std::round(zoomSpeed.Value() * 10.0) / 10.0,
                            Fractal::MinMovieZoomSpeed, Fractal::MaxMovieZoomSpeed);
                        plan.SetZoomMotion(zoomIn, speed);
                        plan.autoRetarget = zoomIn && !plan.start.juliaSet && autoTarget.IsChecked().GetBoolean();
                        plan.targetX = exactX;
                        plan.targetY = exactY;
                        if (!plan.autoRetarget && !(exactXText && targetX.Text() == targetXText) && !Fractal::BigFloat::TryParse(targetX.Text(), plan.targetX))
                            throw std::invalid_argument("Enter a valid target X coordinate.");
                        if (!plan.autoRetarget && !(exactYText && targetY.Text() == targetYText) && !Fractal::BigFloat::TryParse(targetY.Text(), plan.targetY))
                            throw std::invalid_argument("Enter a valid target Y coordinate.");
                        plan.autoScaleIterations = autoIterations;
                        plan.baseIterations = baseIterations;
                        if (autoIterations)
                        {
                            plan.start.maxIterations = Fractal::FractalEngine::RecommendMaxIterations(
                                plan.start.zoom, plan.start.fractalType, baseIterations);
                        }
                        const double roundedCycle = std::round(cycleSpeed.Value() * 20.0) / 20.0;
                        plan.cycleSpeed = (std::abs(roundedCycle) < 1e-6) ? 0.0f : static_cast<float>(roundedCycle);
                        plan.motionSmoothing = motion.IsChecked().GetBoolean();

                        if (!audioState->path.empty())
                        {
                            if (!std::isfinite(audioOffset.Value()) || audioOffset.Value() < 0.0)
                                throw std::invalid_argument("Enter a non-negative audio start offset.");
                            const bool reactEnabled = audioReactCheck.IsChecked().GetBoolean();
                            const bool muxEnabled = audioMuxCheck.IsChecked().GetBoolean();
                            if (!reactEnabled && !muxEnabled)
                                throw std::invalid_argument("Enable visual reactivity, MP4 audio muxing, or clear the audio soundtrack.");
                            plan.audioPath = audioState->path;
                            plan.audioStartOffsetSeconds = audioOffset.Value();
                            plan.audioReactEnabled = reactEnabled;
                            plan.audioMuxEnabled = muxEnabled;
                            const auto presets = Fractal::GetAllAudioReactivityPresets();
                            const int presetIdx = audioPresetCombo.SelectedIndex();
                            const auto chosenPreset = (presetIdx >= 0 && static_cast<size_t>(presetIdx) < presets.size())
                                ? presets[static_cast<size_t>(presetIdx)]
                                : Fractal::AudioReactivityPreset::BeatPulse;
                            if (chosenPreset == Fractal::AudioReactivityPreset::Custom)
                            {
                                plan.audioReactivity = liveAudioSettings;
                                plan.audioReactivity.preset = Fractal::AudioReactivityPreset::Custom;
                            }
                            else
                            {
                                plan.audioReactivity = Fractal::AudioReactivitySettings::FromPreset(chosenPreset);
                                plan.audioReactivity.sensitivity = liveAudioSettings.sensitivity;
                            }
                        }
                        else
                        {
                            plan.audioPath.clear();
                            plan.audioStartOffsetSeconds = 0.0;
                            plan.audioReactEnabled = false;
                            plan.audioMuxEnabled = false;
                        }

                        plan.Validate();
                        if (plan.autoRetarget)
                        {
                            std::random_device random;
                            plan.targetSeed = (static_cast<uint64_t>(random()) << 32) ^ random();
                        }
                    }
                    catch (const std::exception& error)
                    {
                        errorText.Text(to_hstring(error.what()));
                        args.Cancel(true);
                    }
                });

            const auto dialogResult = co_await themed.dialog.ShowAsync();
            clickRevoker.revoke();

            if (dialogResult == ContentDialogResult::Primary && !m_window.IsClosed())
            {
                const HWND hwnd = m_window.RequireWindowHandle();
                const auto selectedPath = ShowSaveFileDialog(
                    hwnd,
                    L"High-quality MP4 movie",
                    L"*.mp4",
                    L"mp4",
                    L"Fractal_Zoom.mp4",
                    L"Save Zoom Movie");

                if (selectedPath && !m_window.IsClosed())
                {
                    m_window.CancelMainRender();
                    m_window.Julia().CancelRender();
                    bool overlayStarted = false;
                    auto rollbackGuard = MakeScopeExit([&]
                    {
                        if (m_movieProgressTimer) m_movieProgressTimer.Stop();
                        if (m_movieExporter)
                        {
                            m_movieExporter->Stop();
                            m_movieExporter.reset();
                        }
                        if (overlayStarted && !m_window.IsClosed())
                        {
                            EndBlockingExportOverlay(false);
                        }
                    });

                    m_movieFps = plan.fps;
                    m_movieHasAudio = plan.HasAudioTrack();
                    m_movieExporter = std::make_unique<Fractal::MovieExporter>(std::move(plan), *selectedPath);

                    overlayStarted = true;
                    BeginBlockingExportOverlay(
                        L"Exporting Zoom Movie",
                        L"Recent movie frame",
                        L"The first rendered frame will appear here. Preview refreshes about every 15 seconds.",
                        L"Movie export progress");

                    if (!m_movieProgressTimer)
                    {
                        m_movieProgressTimer = DispatcherTimer();
                        m_movieProgressTimer.Interval(std::chrono::milliseconds(250));
                        auto weak = m_window.GetWeak();
                        m_movieProgressTimer.Tick([weak](auto&&, auto&&)
                        {
                            if (auto window = weak.get(); window && !window->IsClosed())
                            {
                                window->Export().UpdateMovieProgress();
                            }
                        });
                    }
                    m_movieProgressTimer.Start();
                    UpdateMovieProgress();
                    rollbackGuard.active = false;
                }
            }
        }
        catch (const hresult_error& error)
        {
            if (!m_window.IsClosed()) m_window.HudTimingText().Text(L"Movie export failed: " + error.message());
        }
        catch (const std::exception& error)
        {
            if (!m_window.IsClosed()) m_window.HudTimingText().Text(L"Movie export failed: " + to_hstring(error.what()));
        }
        catch (...)
        {
            if (!m_window.IsClosed()) m_window.HudTimingText().Text(L"Movie export failed due to an unexpected error.");
        }
    }

    void ExportDialogController::UpdateImageProgress()
    {
        if (m_window.IsClosed() || !m_imageExporter) return;
        const auto progress = m_imageExporter->Progress();
        const double pct = (progress.totalRows > 0)
            ? (100.0 * static_cast<double>(std::clamp(progress.completedRows, 0, progress.totalRows)) / static_cast<double>(progress.totalRows))
            : 100.0;
        m_window.MovieProgressBar().Value(pct);

        const double mp = (static_cast<double>(m_imageExportWidth) * static_cast<double>(m_imageExportHeight)) / 1e6;
        std::wostringstream rendered;
        rendered << L"Rendered " << progress.completedRows << L" / " << progress.totalRows << L" rows ("
                 << std::fixed << std::setprecision(1) << pct << L"%)  |  "
                 << m_imageExportWidth << L" x " << m_imageExportHeight << L" (" << mp << L" MP)";
        m_window.MovieRenderedText().Text(rendered.str());
        m_window.MovieElapsedText().Text(L"Elapsed time: " + FormatElapsedTime(progress.elapsedSeconds));

        if (auto preview = m_imageExporter->TakePreview())
        {
            if (UploadPreviewPixels(preview->width, preview->height, preview->pixels))
            {
                std::wostringstream previewText;
                previewText << L"Progressive preview: " << preview->completedRows << L" / " << preview->totalRows << L" rows rendered";
                m_window.MoviePreviewText().Text(previewText.str());
            }
        }

        if (progress.finished)
        {
            if (m_imageProgressTimer) m_imageProgressTimer.Stop();
            m_imageCancelRequested = false;
            m_window.MovieStatusText().Text(
                !progress.error.empty() ? L"Export failed: " + hstring(progress.error)
                : progress.canceled ? L"Export canceled. No partial image was saved."
                : L"Image saved.");
            m_window.MovieCancelButton().Content(box_value(L"Close"));
            m_window.MovieCancelButton().IsEnabled(true);
        }
        else if (m_imageCancelRequested)
        {
            m_window.MovieStatusText().Text(L"Canceling...");
        }
        else if (progress.finalizing || progress.completedRows >= progress.totalRows)
        {
            m_window.MovieStatusText().Text(L"Finalizing PNG...");
        }
        else
        {
            m_window.MovieStatusText().Text(L"Rendering...");
        }
    }

    void ExportDialogController::UpdateMovieProgress()
    {
        if (m_window.IsClosed() || !m_movieExporter) return;
        const auto progress = m_movieExporter->Progress();
        if (progress.total > 0)
        {
            m_window.MovieProgressBar().Value(100.0 * std::min(static_cast<double>(progress.total),
                static_cast<double>(progress.completed) + progress.frameFraction) / progress.total);
        }
        m_window.MovieRenderedText().Text(
            L"Rendered " + FormatFootageTime(progress.completed, m_movieFps) + L" of " +
            FormatFootageTime(progress.total, m_movieFps) + L"  |  " +
            to_hstring(progress.completed) + L" / " + to_hstring(progress.total) + L" frames");
        m_window.MovieElapsedText().Text(L"Elapsed time: " + FormatElapsedTime(progress.elapsedSeconds));

        if (auto preview = m_movieExporter->TakePreview())
        {
            if (UploadPreviewPixels(preview->width, preview->height, preview->pixels))
            {
                m_window.MoviePreviewText().Text(
                    L"Preview at " + FormatFootageTime(preview->frame, m_movieFps) +
                    L" of footage | updates about every 15 seconds");
            }
        }

        if (progress.finished)
        {
            if (m_movieProgressTimer) m_movieProgressTimer.Stop();
            m_window.MovieStatusText().Text(
                !progress.error.empty() ? L"Export failed: " + hstring(progress.error)
                : progress.canceled ? L"Export canceled. No partial movie was saved."
                : L"Movie saved.");
            m_window.MovieCancelButton().Content(box_value(L"Close"));
            m_window.MovieCancelButton().IsEnabled(true);
        }
        else if (progress.planning)
        {
            m_window.MovieStatusText().Text(
                m_movieHasAudio
                    ? L"Analyzing audio soundtrack & planning movie..."
                    : L"Finding interesting zoom targets...");
        }
        else if (progress.completed == progress.total)
        {
            m_window.MovieStatusText().Text(L"Finalizing movie...");
        }
        else
        {
            m_window.MovieStatusText().Text(L"Rendering...");
        }
    }

    void ExportDialogController::HandleImageCancelClick()
    {
        if (!m_imageExporter) return;
        if (!m_imageExporter->Progress().finished)
        {
            m_imageCancelRequested = true;
            m_imageExporter->Cancel();
            m_window.MovieCancelButton().IsEnabled(false);
            m_window.MovieStatusText().Text(L"Canceling...");
        }
        else
        {
            const auto finalProgress = m_imageExporter->Progress();
            m_imageCancelRequested = false;
            m_imageExporter.reset();
            if (!finalProgress.canceled && finalProgress.error.empty())
            {
                (m_imageExportJulia ? m_window.JuliaTimingText() : m_window.HudTimingText()).Text(
                    L"High-resolution image exported (" + to_hstring(m_imageExportWidth) + L"x" + to_hstring(m_imageExportHeight) + L").");
            }
            EndBlockingExportOverlay();
        }
    }

    void ExportDialogController::OnCancelOverlayClick()
    {
        if (m_imageExporter)
        {
            HandleImageCancelClick();
            return;
        }
        if (!m_movieExporter) return;
        if (!m_movieExporter->Progress().finished)
        {
            m_movieExporter->Cancel();
            m_window.MovieCancelButton().IsEnabled(false);
            m_window.MovieStatusText().Text(L"Canceling...");
        }
        else
        {
            m_movieExporter.reset();
            EndBlockingExportOverlay();
        }
    }

    void ExportDialogController::CopyMainCoordinates()
    {
        Fractal::ViewState state{};
        state.config = m_window.PresentationCamera();
        state.palette = m_window.Palette().SnapshotSettings();
        m_window.CopyTextToClipboard(
            Fractal::SerializeViewState(state),
            m_window.HudTimingText(),
            L"Coordinates copied to clipboard!");
    }

    void ExportDialogController::ImportConfigFromJsonUtf8(
        std::string_view jsonUtf8,
        wchar_t const* successMessage)
    {
        Fractal::ViewState parsed{};
        bool loadedIterations = false;
        Fractal::ApplyViewStateJson(std::string(jsonUtf8), parsed, loadedIterations);
        m_window.ApplyImportedViewState(parsed, loadedIterations, successMessage);
    }

    IAsyncAction ExportDialogController::PasteConfigFromClipboardAsync()
    {
        if (m_window.IsClosed() || IsBlockingExportActive() || m_window.IsModalDialogOpen())
        {
            co_return;
        }

        auto lifetime = m_window.GetStrong();
        m_configImporting = true;
        UpdateExportButtonsEnabled();
        auto stateGuard = MakeScopeExit([this]()
        {
            m_configImporting = false;
            if (!m_window.IsClosed()) UpdateExportButtonsEnabled();
        });

        try
        {
            auto content = winrt::Windows::ApplicationModel::DataTransfer::Clipboard::GetContent();
            if (!content || !content.Contains(winrt::Windows::ApplicationModel::DataTransfer::StandardDataFormats::Text()))
            {
                if (!m_window.IsClosed())
                {
                    m_window.HudTimingText().Text(L"Clipboard does not contain config JSON text.");
                }
                co_return;
            }

            const hstring clipText = co_await content.GetTextAsync();
            if (m_window.IsClosed() || IsBlockingExportActive()) co_return;

            const std::string jsonUtf8 = Fractal::detail::WideToUtf8(std::wstring_view(clipText));
            if (jsonUtf8.empty())
            {
                m_window.HudTimingText().Text(L"Clipboard text is empty.");
                co_return;
            }

            ImportConfigFromJsonUtf8(jsonUtf8, L"Config imported from clipboard.");
        }
        catch (const winrt::hresult_error& error)
        {
            if (!m_window.IsClosed())
            {
                m_window.HudTimingText().Text(L"Paste config failed: " + error.message());
            }
        }
        catch (const std::exception& error)
        {
            if (!m_window.IsClosed())
            {
                m_window.HudTimingText().Text(L"Paste config failed: " + to_hstring(error.what()));
            }
        }
        catch (...)
        {
            if (!m_window.IsClosed())
            {
                m_window.HudTimingText().Text(L"Paste config failed due to an unexpected error.");
            }
        }
    }

    IAsyncAction ExportDialogController::ImportConfigFromPathAsync(std::wstring path)
    {
        if (path.empty() || m_window.IsClosed() || IsBlockingExportActive() || m_window.IsModalDialogOpen())
        {
            co_return;
        }

        auto lifetime = m_window.GetStrong();
        m_configImporting = true;
        UpdateExportButtonsEnabled();
        auto stateGuard = MakeScopeExit([this]()
        {
            m_configImporting = false;
            if (!m_window.IsClosed()) UpdateExportButtonsEnabled();
        });

        try
        {
            const std::filesystem::path fsPath(path);
            const std::wstring ext = LowercaseExtension(fsPath);
            if (!ext.empty() && ext != L".png" && ext != L".json")
            {
                throw std::invalid_argument("Unsupported file type. Choose or drop an exported .png or .json config file.");
            }

            Fractal::ViewState parsed{};
            bool loadedIterations = false;
            bool wasPng = false;
            std::exception_ptr loadError;

            {
                winrt::apartment_context uiThread;
                co_await winrt::resume_background();
                try
                {
                    const std::string jsonUtf8 = Fractal::LoadViewStateJsonFromFile(fsPath, &wasPng);
                    Fractal::ApplyViewStateJson(jsonUtf8, parsed, loadedIterations);
                }
                catch (...)
                {
                    loadError = std::current_exception();
                }
                co_await uiThread;
            }

            if (loadError)
            {
                std::rethrow_exception(loadError);
            }
            if (m_window.IsClosed() || IsBlockingExportActive()) co_return;

            m_window.ApplyImportedViewState(
                parsed,
                loadedIterations,
                wasPng ? L"View restored from PNG metadata." : L"Config imported from JSON file.");
        }
        catch (const winrt::hresult_error& error)
        {
            if (!m_window.IsClosed())
            {
                m_window.HudTimingText().Text(L"Import failed: " + error.message());
            }
        }
        catch (const std::exception& error)
        {
            if (!m_window.IsClosed())
            {
                m_window.HudTimingText().Text(L"Import failed: " + to_hstring(error.what()));
            }
        }
        catch (...)
        {
            if (!m_window.IsClosed())
            {
                m_window.HudTimingText().Text(L"Import failed due to an unexpected error.");
            }
        }
    }

    IAsyncAction ExportDialogController::ImportConfigFromFileDialogAsync()
    {
        if (m_window.IsClosed() || IsBlockingExportActive() || m_window.IsModalDialogOpen())
        {
            co_return;
        }

        auto lifetime = m_window.GetStrong();
        std::optional<std::wstring> selectedPath;
        {
            m_configImporting = true;
            UpdateExportButtonsEnabled();
            auto pickerGuard = MakeScopeExit([this]()
            {
                m_configImporting = false;
                if (!m_window.IsClosed()) UpdateExportButtonsEnabled();
            });

            try
            {
                selectedPath = ShowOpenConfigDialog(
                    m_window.RequireWindowHandle(),
                    L"Import Fractal Config or PNG");
            }
            catch (const winrt::hresult_error& error)
            {
                if (!m_window.IsClosed())
                {
                    m_window.HudTimingText().Text(L"Import failed: " + error.message());
                }
                co_return;
            }
            catch (const std::exception& error)
            {
                if (!m_window.IsClosed())
                {
                    m_window.HudTimingText().Text(L"Import failed: " + to_hstring(error.what()));
                }
                co_return;
            }
        }

        if (selectedPath && !m_window.IsClosed())
        {
            co_await ImportConfigFromPathAsync(std::move(*selectedPath));
        }
    }

    IAsyncAction ExportDialogController::HandleWindowDropAsync(DragEventArgs e)
    {
        auto deferral = e.GetDeferral();
        auto lifetime = m_window.GetStrong();
        auto finishGuard = MakeScopeExit([this, deferral]()
        {
            if (!m_window.IsClosed() && m_window.DropTargetOverlay())
            {
                m_window.DropTargetOverlay().Visibility(Visibility::Collapsed);
            }
            deferral.Complete();
        });

        if (m_window.DropTargetOverlay())
        {
            m_window.DropTargetOverlay().Visibility(Visibility::Collapsed);
        }
        if (m_window.IsClosed() || IsBlockingExportActive() || m_window.IsModalDialogOpen())
        {
            co_return;
        }

        try
        {
            auto dataView = e.DataView();
            if (dataView && dataView.Contains(winrt::Windows::ApplicationModel::DataTransfer::StandardDataFormats::StorageItems()))
            {
                auto items = co_await dataView.GetStorageItemsAsync();
                if (m_window.IsClosed() || IsBlockingExportActive()) co_return;

                std::wstring droppedPath;
                if (items)
                {
                    for (uint32_t i = 0; i < items.Size(); ++i)
                    {
                        if (auto storageFile = items.GetAt(i).try_as<winrt::Windows::Storage::StorageFile>())
                        {
                            droppedPath = std::wstring(storageFile.Path());
                            if (!droppedPath.empty()) break;
                        }
                    }
                }
                if (droppedPath.empty())
                {
                    m_window.HudTimingText().Text(L"Drop an exported .png, .json config, or palette (.map, .ugr, .kfr) file.");
                    co_return;
                }

                const std::wstring ext = LowercaseExtension(std::filesystem::path(droppedPath));
                if (ext == L".map" || ext == L".ugr" || ext == L".upr" || ext == L".kfr" || ext == L".kfp")
                {
                    co_await m_window.Library().ImportExternalPaletteFromPathAsync(std::move(droppedPath));
                }
                else
                {
                    co_await ImportConfigFromPathAsync(std::move(droppedPath));
                }
            }
            else if (dataView && dataView.Contains(winrt::Windows::ApplicationModel::DataTransfer::StandardDataFormats::Text()))
            {
                const hstring droppedText = co_await dataView.GetTextAsync();
                if (m_window.IsClosed() || IsBlockingExportActive() || m_window.IsModalDialogOpen()) co_return;

                const std::string jsonUtf8 = Fractal::detail::WideToUtf8(std::wstring_view(droppedText));
                ImportConfigFromJsonUtf8(jsonUtf8, L"Config imported from dropped text.");
            }
        }
        catch (const winrt::hresult_error& error)
        {
            if (!m_window.IsClosed())
            {
                m_window.HudTimingText().Text(L"Drop import failed: " + error.message());
            }
        }
        catch (const std::exception& error)
        {
            if (!m_window.IsClosed())
            {
                m_window.HudTimingText().Text(L"Drop import failed: " + to_hstring(error.what()));
            }
        }
        catch (...)
        {
            if (!m_window.IsClosed())
            {
                m_window.HudTimingText().Text(L"Drop import failed due to an unexpected error.");
            }
        }
    }
}
