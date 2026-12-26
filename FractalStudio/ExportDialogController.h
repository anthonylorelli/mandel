#pragma once

#include "ImageExport.h"
#include "MovieExport.h"

#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Windows.Foundation.h>

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace winrt::FractalStudio::implementation
{
    struct MainWindow;

    class ExportDialogController
    {
    public:
        explicit ExportDialogController(MainWindow& window) noexcept;

        void Shutdown();

        bool IsBlockingExportActive() const noexcept
        {
            return m_movieExporter != nullptr || m_imageExporter != nullptr;
        }

        bool IsExportDialogOpen() const noexcept
        {
            return m_movieSetup || m_imageExporting || m_configImporting;
        }

        void UpdateExportButtonsEnabled();
        void SyncActiveDialogTheme();

        static std::optional<std::wstring> ShowSaveFileDialog(
            HWND hwnd,
            wchar_t const* filterName,
            wchar_t const* filterSpec,
            wchar_t const* defaultExt,
            std::wstring const& suggestedName,
            wchar_t const* dialogTitle);

        static std::optional<std::wstring> ShowOpenFileDialog(
            HWND hwnd,
            std::span<const COMDLG_FILTERSPEC> filters,
            wchar_t const* dialogTitle);

        winrt::Windows::Foundation::IAsyncAction ExportViewportAsync(bool julia);
        winrt::Windows::Foundation::IAsyncAction ExportMovieAsync();
        winrt::Windows::Foundation::IAsyncAction PasteConfigFromClipboardAsync();
        winrt::Windows::Foundation::IAsyncAction ImportConfigFromFileDialogAsync();
        winrt::Windows::Foundation::IAsyncAction ImportConfigFromPathAsync(std::wstring path);
        winrt::Windows::Foundation::IAsyncAction HandleWindowDropAsync(winrt::Microsoft::UI::Xaml::DragEventArgs e);
        void ImportConfigFromJsonUtf8(std::string_view jsonUtf8, wchar_t const* successMessage);
        void OnCancelOverlayClick();
        void UpdateImageProgress();
        void UpdateMovieProgress();
        void CopyMainCoordinates();

    private:
        struct ThemedDialog
        {
            winrt::Microsoft::UI::Xaml::Controls::ContentDialog dialog;
            winrt::Microsoft::UI::Xaml::FrameworkElement::ActualThemeChanged_revoker themeRevoker{};
        };

        ThemedDialog CreateThemedDialog(
            wchar_t const* title,
            winrt::Microsoft::UI::Xaml::UIElement const& content);

        static std::optional<std::wstring> ShowOpenConfigDialog(
            HWND hwnd,
            wchar_t const* dialogTitle);

        void BeginBlockingExportOverlay(
            wchar_t const* title,
            wchar_t const* previewAutoName,
            wchar_t const* previewPrompt,
            wchar_t const* progressAutoName);

        void EndBlockingExportOverlay(bool resumeRendering = true);

        bool UploadPreviewPixels(int width, int height, const std::vector<uint32_t>& pixels);
        void HandleImageCancelClick();

        MainWindow& m_window;
        winrt::weak_ref<winrt::Microsoft::UI::Xaml::Controls::ContentDialog> m_activeDialog{};
        std::unique_ptr<Fractal::MovieExporter> m_movieExporter;
        winrt::Microsoft::UI::Xaml::DispatcherTimer m_movieProgressTimer{ nullptr };
        bool m_movieSetup{ false };
        int m_movieFps{ 30 };
        bool m_movieHasAudio{ false };

        std::unique_ptr<Fractal::ImageExporter> m_imageExporter;
        winrt::Microsoft::UI::Xaml::DispatcherTimer m_imageProgressTimer{ nullptr };
        winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap m_previewBitmap{ nullptr };
        int m_imageExportWidth{ 0 };
        int m_imageExportHeight{ 0 };
        bool m_imageExportJulia{ false };
        bool m_imageCancelRequested{ false };
        bool m_imageExporting{ false };
        bool m_configImporting{ false };
    };
}
