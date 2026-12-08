#pragma once

#include "PaletteTools.h"
#include "UserLibrary.h"

#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Windows.Foundation.h>

#include <string>
#include <vector>

namespace winrt::MandelbrotViewer::implementation
{
    struct MainWindow;

    class UserLibraryController
    {
    public:
        explicit UserLibraryController(MainWindow& window) noexcept;

        void Initialize();
        void Shutdown();

        bool IsDialogOpen() const noexcept { return m_dialogOpen; }
        void SyncActiveDialogTheme();

        const Mandelbrot::UserLibraryStore& Store() const noexcept { return m_store; }
        const std::vector<Mandelbrot::UserPalette>& Palettes() const noexcept { return m_store.Palettes(); }

        void PopulateBookmarks(bool selectDefaultOverview = true);
        void OnBookmarkSelectionChanged();

        winrt::Windows::Foundation::IAsyncAction SaveCurrentBookmarkAsync();
        winrt::Windows::Foundation::IAsyncAction ShowManageBookmarksDialogAsync();

        winrt::Windows::Foundation::IAsyncAction SaveCurrentPaletteAsync();
        winrt::Windows::Foundation::IAsyncAction ShowManagePalettesDialogAsync();

        winrt::Windows::Foundation::IAsyncAction ImportExternalPaletteDialogAsync();
        winrt::Windows::Foundation::IAsyncAction ImportExternalPaletteFromPathAsync(std::wstring path);

    private:
        struct DisplayedBookmarkEntry
        {
            bool isUser{ false };
            std::string userId;
            size_t builtInIndex{ 0 };
        };

        struct ThemedDialog
        {
            winrt::Microsoft::UI::Xaml::Controls::ContentDialog dialog;
            winrt::Microsoft::UI::Xaml::FrameworkElement::ActualThemeChanged_revoker themeRevoker{};
        };

        ThemedDialog CreateThemedDialog(
            wchar_t const* title,
            winrt::Microsoft::UI::Xaml::UIElement const& content,
            wchar_t const* primaryText = nullptr,
            wchar_t const* secondaryText = nullptr,
            wchar_t const* closeText = L"Cancel");

        void ApplyUserBookmark(const Mandelbrot::UserBookmark& bookmark);
        winrt::Windows::Foundation::IAsyncAction ShowMultiPalettePickerAsync(
            std::vector<Mandelbrot::ImportedPalette> palettes);

        MainWindow& m_window;
        Mandelbrot::UserLibraryStore m_store;
        std::vector<DisplayedBookmarkEntry> m_displayedBookmarks;
        winrt::weak_ref<winrt::Microsoft::UI::Xaml::Controls::ContentDialog> m_activeDialog{};
        bool m_dialogOpen{ false };
    };
}
