#include "pch.h"
#include "UserLibraryController.h"
#include "ExportDialogController.h"
#include "MainWindow.xaml.h"
#include "ViewportInteractionHelper.h"
#include "ViewStateJson.h"

#include <winrt/Microsoft.UI.Text.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Media::Imaging;
using namespace winrt::Windows::Foundation;

namespace winrt::MandelbrotViewer::implementation
{
    namespace
    {
        std::wstring LowercaseExtension(const std::filesystem::path& path)
        {
            std::wstring ext = path.extension().wstring();
            for (wchar_t& ch : ext)
            {
                ch = static_cast<wchar_t>(std::towlower(ch));
            }
            return ext;
        }

        Media::Brush TryLookupBrush(wchar_t const* key)
        {
            const auto app = Application::Current();
            const auto resources = app ? app.Resources() : nullptr;
            if (!resources) return nullptr;
            if (const auto obj = resources.TryLookup(box_value(key)))
            {
                return obj.try_as<Media::Brush>();
            }
            return nullptr;
        }

        DataTemplate TryLookupDialogHeaderTemplate()
        {
            const auto app = Application::Current();
            const auto resources = app ? app.Resources() : nullptr;
            if (!resources) return nullptr;
            if (const auto obj = resources.TryLookup(box_value(L"ExportDialogFieldHeaderTemplate")))
            {
                return obj.try_as<DataTemplate>();
            }
            return nullptr;
        }

        Border BuildSwatchBorder(const Mandelbrot::ColorTheme& theme, double width, double height)
        {
            Image img;
            img.Source(CreatePaletteSwatchBitmap(theme, static_cast<int>(std::lround(width))));
            img.Width(width);
            img.Height(height);
            img.Stretch(Media::Stretch::Fill);

            Border border;
            border.Width(width);
            border.Height(height);
            border.CornerRadius(CornerRadius{ 3, 3, 3, 3 });
            border.BorderThickness(Thickness{ 1, 1, 1, 1 });
            if (auto stroke = TryLookupBrush(L"CardStrokeColorDefaultBrush"))
            {
                border.BorderBrush(stroke);
            }
            border.Child(img);
            return border;
        }

        Mandelbrot::ColorTheme BuildThemeFromPalette(const Mandelbrot::UserPalette& palette)
        {
            Mandelbrot::ColorTheme theme;
            theme.SetInterpolation(palette.interpolation);
            theme.SetStops(palette.stops);
            return theme;
        }

        Mandelbrot::ColorTheme BuildThemeFromImported(const Mandelbrot::ImportedPalette& palette)
        {
            Mandelbrot::ColorTheme theme;
            theme.SetInterpolation(palette.interpolation);
            theme.SetStops(palette.stops);
            return theme;
        }

        std::wstring FormatBookmarkSubtitle(const Mandelbrot::UserBookmark& bm)
        {
            std::wostringstream ss;
            ss << Mandelbrot::GetFractalTypeName(bm.state.config.fractalType);
            if (bm.state.config.juliaSet)
            {
                ss << L" Julia";
            }
            ss << L" \u2022 " << std::wstring_view(FormatZoom(bm.state.config.zoom));
            if (bm.includePalette)
            {
                ss << L" \u2022 +Palette";
            }
            if (!bm.notes.empty())
            {
                ss << L" \u2022 " << bm.notes;
            }
            return ss.str();
        }

        std::wstring BuildDefaultBookmarkName(const Mandelbrot::FractalConfig& cfg)
        {
            std::wostringstream ss;
            ss << Mandelbrot::GetFractalTypeName(cfg.fractalType);
            if (cfg.juliaSet)
            {
                ss << L" Julia (" << std::wstring_view(FormatFloat(cfg.juliaX.ToDouble(), 3))
                   << L", " << std::wstring_view(FormatFloat(cfg.juliaY.ToDouble(), 3)) << L")";
            }
            else
            {
                ss << L" @ " << std::wstring_view(FormatZoom(cfg.zoom));
            }
            return ss.str();
        }
    }

    UserLibraryController::UserLibraryController(MainWindow& window) noexcept
        : m_window(window)
        , m_store(Mandelbrot::UserLibraryStore::DefaultDirectory())
    {
    }

    void UserLibraryController::Initialize()
    {
        const auto loadRes = m_store.LoadAll();
        if (loadRes.recoveredFromCorruption && !loadRes.warningMessage.empty() && m_window.HudTimingText())
        {
            m_window.HudTimingText().Text(winrt::hstring(loadRes.warningMessage));
        }
    }

    void UserLibraryController::Shutdown()
    {
        m_activeDialog = {};
    }

    void UserLibraryController::SyncActiveDialogTheme()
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

    UserLibraryController::ThemedDialog UserLibraryController::CreateThemedDialog(
        wchar_t const* title,
        UIElement const& content,
        wchar_t const* primaryText,
        wchar_t const* secondaryText,
        wchar_t const* closeText)
    {
        auto root = m_window.WindowRoot();
        ContentDialog dialog;
        dialog.XamlRoot(root.XamlRoot());
        dialog.RequestedTheme(m_window.IsHighContrast() ? ElementTheme::Default : root.ActualTheme());
        dialog.Title(box_value(title));
        dialog.Content(content);
        if (primaryText && *primaryText)
        {
            dialog.PrimaryButtonText(primaryText);
            dialog.DefaultButton(ContentDialogButton::Primary);
        }
        if (secondaryText && *secondaryText)
        {
            dialog.SecondaryButtonText(secondaryText);
        }
        if (closeText && *closeText)
        {
            dialog.CloseButtonText(closeText);
        }
        m_activeDialog = make_weak(dialog);

        auto themeRevoker = root.ActualThemeChanged(
            winrt::auto_revoke,
            [weakWin = m_window.GetWeak()](auto&&, auto&&)
            {
                if (auto win = weakWin.get(); win && !win->IsClosed())
                {
                    win->Library().SyncActiveDialogTheme();
                }
            });

        return ThemedDialog{ std::move(dialog), std::move(themeRevoker) };
    }

    void UserLibraryController::PopulateBookmarks(bool selectDefaultOverview)
    {
        if (m_window.IsClosed() || !m_window.BookmarksComboBox()) return;

        ScopedEventSuppress suppress(m_window.SuppressEventDepth());
        auto combo = m_window.BookmarksComboBox();
        combo.Items().Clear();
        m_displayedBookmarks.clear();

        const auto activeType = m_window.Config().fractalType;
        const auto userIndices = m_store.BookmarkIndicesForFractal(activeType);
        const auto& allUser = m_store.Bookmarks();
        for (size_t idx : userIndices)
        {
            const auto& bm = allUser[idx];
            const std::wstring label = L"\u2605 " + bm.name;
            combo.Items().Append(box_value(label));
            m_displayedBookmarks.push_back(DisplayedBookmarkEntry{ true, bm.id, 0 });
        }

        const auto& builtIn = Mandelbrot::GetBookmarks(activeType);
        for (size_t i = 0; i < builtIn.size(); ++i)
        {
            combo.Items().Append(box_value(builtIn[i].name));
            m_displayedBookmarks.push_back(DisplayedBookmarkEntry{ false, {}, i });
        }

        if (selectDefaultOverview && !builtIn.empty())
        {
            combo.SelectedIndex(static_cast<int>(userIndices.size()));
        }
        else
        {
            combo.SelectedIndex(-1);
        }
    }

    void UserLibraryController::ApplyUserBookmark(const Mandelbrot::UserBookmark& bookmark)
    {
        const std::wstring msg = L"Loaded bookmark: " + bookmark.name;
        m_window.ApplyImportedViewState(
            bookmark.state,
            bookmark.hasExplicitIterations,
            msg.c_str(),
            bookmark.includePalette);

        // Highlight the selected user bookmark in BookmarksComboBox when it matches the active fractal.
        if (m_window.BookmarksComboBox())
        {
            ScopedEventSuppress suppress(m_window.SuppressEventDepth());
            for (size_t i = 0; i < m_displayedBookmarks.size(); ++i)
            {
                if (m_displayedBookmarks[i].isUser && m_displayedBookmarks[i].userId == bookmark.id)
                {
                    m_window.BookmarksComboBox().SelectedIndex(static_cast<int>(i));
                    break;
                }
            }
        }
    }

    void UserLibraryController::OnBookmarkSelectionChanged()
    {
        if (m_window.IsSuppressingEvents() || m_window.IsClosed()) return;
        if (m_window.Export().IsBlockingExportActive()) return;

        const int index = m_window.BookmarksComboBox().SelectedIndex();
        if (index < 0 || index >= static_cast<int>(m_displayedBookmarks.size())) return;

        const auto entry = m_displayedBookmarks[static_cast<size_t>(index)];
        if (entry.isUser)
        {
            if (const auto* bm = m_store.FindBookmark(entry.userId))
            {
                const Mandelbrot::UserBookmark copy = *bm;
                ApplyUserBookmark(copy);
            }
        }
        else
        {
            const auto& builtIn = Mandelbrot::GetBookmarks(m_window.Config().fractalType);
            if (entry.builtInIndex < builtIn.size())
            {
                m_window.ApplyBuiltInBookmarkSelection(builtIn[entry.builtInIndex]);
            }
        }
    }

    IAsyncAction UserLibraryController::SaveCurrentBookmarkAsync()
    {
        if (m_window.IsClosed() || m_window.Export().IsBlockingExportActive() || m_window.IsModalDialogOpen())
        {
            co_return;
        }

        auto lifetime = m_window.GetStrong();
        m_dialogOpen = true;
        m_window.Export().UpdateExportButtonsEnabled();
        auto guard = MakeScopeExit([this]()
        {
            m_dialogOpen = false;
            m_activeDialog = {};
            if (!m_window.IsClosed()) m_window.Export().UpdateExportButtonsEnabled();
        });

        // Snapshot current views before dialog suspension.
        const auto mainCamera = m_window.PresentationCamera();
        const bool juliaVisible = m_window.Julia().IsVisible();
        const auto juliaCamera = juliaVisible ? m_window.Julia().CurrentConfig() : Mandelbrot::MandelbrotConfig{};
        const auto paletteSnap = m_window.Palette().SnapshotSettings();
        const bool explicitIterations = !m_window.AutoScaleIterations();

        StackPanel panel;
        panel.Spacing(10);
        panel.MinWidth(340);

        const auto headerTemplate = TryLookupDialogHeaderTemplate();
        ComboBox sourceCombo;
        if (juliaVisible)
        {
            sourceCombo.Header(box_value(L"View to Bookmark"));
            if (headerTemplate) sourceCombo.HeaderTemplate(headerTemplate);
            sourceCombo.HorizontalAlignment(HorizontalAlignment::Stretch);
            sourceCombo.Items().Append(box_value(L"Main Fractal Viewport"));
            sourceCombo.Items().Append(box_value(L"Julia Companion Viewport"));
            sourceCombo.SelectedIndex(0);
            panel.Children().Append(sourceCombo);
        }

        TextBox nameBox;
        nameBox.Header(box_value(L"Bookmark Name"));
        if (headerTemplate) nameBox.HeaderTemplate(headerTemplate);
        nameBox.PlaceholderText(L"Enter a name for this location");
        nameBox.Text(BuildDefaultBookmarkName(mainCamera));
        nameBox.SelectAll();
        panel.Children().Append(nameBox);

        TextBox notesBox;
        notesBox.Header(box_value(L"Notes (optional)"));
        if (headerTemplate) notesBox.HeaderTemplate(headerTemplate);
        notesBox.PlaceholderText(L"Short description or discovery notes");
        panel.Children().Append(notesBox);

        CheckBox includePaletteCheck;
        includePaletteCheck.Content(box_value(L"Include color palette & lighting"));
        includePaletteCheck.IsChecked(true);
        panel.Children().Append(includePaletteCheck);

        TextBlock errorText;
        errorText.Visibility(Visibility::Collapsed);
        errorText.TextWrapping(TextWrapping::Wrap);
        if (auto errBrush = TryLookupBrush(L"StopActionForegroundBrush"))
        {
            errorText.Foreground(errBrush);
        }
        panel.Children().Append(errorText);

        if (juliaVisible)
        {
            sourceCombo.SelectionChanged([&](auto&&, auto&&)
            {
                const bool useJulia = (sourceCombo.SelectedIndex() == 1);
                nameBox.Text(BuildDefaultBookmarkName(useJulia ? juliaCamera : mainCamera));
            });
        }

        auto themed = CreateThemedDialog(L"Save Bookmark", panel, L"Save", nullptr, L"Cancel");
        auto clickRevoker = themed.dialog.PrimaryButtonClick(
            winrt::auto_revoke,
            [&](auto&&, ContentDialogButtonClickEventArgs const& args)
            {
                const std::wstring trimmed = Mandelbrot::UserLibraryStore::TrimWide(std::wstring_view(nameBox.Text()));
                if (trimmed.empty())
                {
                    errorText.Text(L"Enter a bookmark name.");
                    errorText.Visibility(Visibility::Visible);
                    args.Cancel(true);
                }
            });

        const auto result = co_await themed.dialog.ShowAsync();
        clickRevoker.revoke();

        if (result == ContentDialogResult::Primary && !m_window.IsClosed())
        {
            try
            {
                const bool useJulia = juliaVisible && sourceCombo.SelectedIndex() == 1;
                Mandelbrot::UserBookmark bm{};
                bm.name = Mandelbrot::UserLibraryStore::TrimWide(std::wstring_view(nameBox.Text()));
                bm.notes = Mandelbrot::UserLibraryStore::TrimWide(std::wstring_view(notesBox.Text()));
                auto checked = includePaletteCheck.IsChecked();
                bm.includePalette = checked && checked.Value();
                bm.hasExplicitIterations = explicitIterations;
                bm.state.config = useJulia ? juliaCamera : mainCamera;
                bm.state.palette = paletteSnap;

                const auto& saved = m_store.AddBookmark(std::move(bm));
                const std::string savedId = saved.id;
                const std::wstring savedName = saved.name;
                m_store.SaveBookmarks();

                PopulateBookmarks(false);
                if (m_window.BookmarksComboBox())
                {
                    ScopedEventSuppress suppress(m_window.SuppressEventDepth());
                    for (size_t i = 0; i < m_displayedBookmarks.size(); ++i)
                    {
                        if (m_displayedBookmarks[i].isUser && m_displayedBookmarks[i].userId == savedId)
                        {
                            m_window.BookmarksComboBox().SelectedIndex(static_cast<int>(i));
                            break;
                        }
                    }
                }
                if (m_window.HudTimingText())
                {
                    m_window.HudTimingText().Text(winrt::hstring(L"Saved bookmark: " + savedName));
                }
            }
            catch (const std::exception& ex)
            {
                m_store.LoadBookmarks();
                if (!m_window.IsClosed())
                {
                    PopulateBookmarks(false);
                    if (m_window.HudTimingText())
                    {
                        m_window.HudTimingText().Text(L"Save bookmark failed: " + to_hstring(ex.what()));
                    }
                }
            }
        }
    }

    IAsyncAction UserLibraryController::ShowManageBookmarksDialogAsync()
    {
        if (m_window.IsClosed() || m_window.Export().IsBlockingExportActive() || m_window.IsModalDialogOpen())
        {
            co_return;
        }

        auto lifetime = m_window.GetStrong();
        m_dialogOpen = true;
        m_window.Export().UpdateExportButtonsEnabled();
        auto guard = MakeScopeExit([this]()
        {
            m_dialogOpen = false;
            m_activeDialog = {};
            if (!m_window.IsClosed()) m_window.Export().UpdateExportButtonsEnabled();
        });

        StackPanel rootPanel;
        rootPanel.Spacing(10);
        rootPanel.MinWidth(440);

        TextBlock emptyHint;
        emptyHint.Text(L"No saved bookmarks yet. Use Save (Ctrl+D) or Import JSON to add locations.");
        emptyHint.TextWrapping(TextWrapping::Wrap);
        if (auto sec = TryLookupBrush(L"TextFillColorSecondaryBrush")) emptyHint.Foreground(sec);
        rootPanel.Children().Append(emptyHint);

        ListView listView;
        listView.Height(250);
        listView.SelectionMode(ListViewSelectionMode::Single);
        rootPanel.Children().Append(listView);

        // Inline rename bar
        Grid renameRow;
        renameRow.ColumnSpacing(8);
        ColumnDefinition rCol0, rCol1;
        rCol0.Width(GridLength{ 1.0, GridUnitType::Star });
        rCol1.Width(GridLength{ 0.0, GridUnitType::Auto });
        renameRow.ColumnDefinitions().Append(rCol0);
        renameRow.ColumnDefinitions().Append(rCol1);

        TextBox renameBox;
        renameBox.PlaceholderText(L"Selected bookmark name");
        Grid::SetColumn(renameBox, 0);
        renameRow.Children().Append(renameBox);

        Button renameBtn;
        renameBtn.Content(box_value(L"Rename"));
        Grid::SetColumn(renameBtn, 1);
        renameRow.Children().Append(renameBtn);
        rootPanel.Children().Append(renameRow);

        // Action row: Load, Up, Down, Delete
        Grid actionRow;
        actionRow.ColumnSpacing(8);
        for (int c = 0; c < 4; ++c)
        {
            ColumnDefinition col;
            col.Width(GridLength{ 1.0, GridUnitType::Star });
            actionRow.ColumnDefinitions().Append(col);
        }
        Button loadBtn;   loadBtn.Content(box_value(L"Load"));      loadBtn.HorizontalAlignment(HorizontalAlignment::Stretch);   Grid::SetColumn(loadBtn, 0);
        Button upBtn;     upBtn.Content(box_value(L"Move Up"));     upBtn.HorizontalAlignment(HorizontalAlignment::Stretch);     Grid::SetColumn(upBtn, 1);
        Button downBtn;   downBtn.Content(box_value(L"Move Down")); downBtn.HorizontalAlignment(HorizontalAlignment::Stretch);   Grid::SetColumn(downBtn, 2);
        Button deleteBtn; deleteBtn.Content(box_value(L"Delete"));  deleteBtn.HorizontalAlignment(HorizontalAlignment::Stretch); Grid::SetColumn(deleteBtn, 3);
        actionRow.Children().Append(loadBtn);
        actionRow.Children().Append(upBtn);
        actionRow.Children().Append(downBtn);
        actionRow.Children().Append(deleteBtn);
        rootPanel.Children().Append(actionRow);

        // Bundle Import / Export row
        Grid ioRow;
        ioRow.ColumnSpacing(8);
        for (int c = 0; c < 2; ++c)
        {
            ColumnDefinition col;
            col.Width(GridLength{ 1.0, GridUnitType::Star });
            ioRow.ColumnDefinitions().Append(col);
        }
        Button importBtn; importBtn.Content(box_value(L"Import JSON...")); importBtn.HorizontalAlignment(HorizontalAlignment::Stretch); Grid::SetColumn(importBtn, 0);
        Button exportBtn; exportBtn.Content(box_value(L"Export JSON...")); exportBtn.HorizontalAlignment(HorizontalAlignment::Stretch); Grid::SetColumn(exportBtn, 1);
        ioRow.Children().Append(importBtn);
        ioRow.Children().Append(exportBtn);
        rootPanel.Children().Append(ioRow);

        TextBlock statusText;
        statusText.FontSize(12);
        statusText.TextWrapping(TextWrapping::Wrap);
        if (auto sec = TryLookupBrush(L"TextFillColorSecondaryBrush")) statusText.Foreground(sec);
        rootPanel.Children().Append(statusText);

        std::optional<Mandelbrot::UserBookmark> bookmarkToLoad;
        auto themed = CreateThemedDialog(L"Manage Saved Bookmarks", rootPanel, nullptr, nullptr, L"Close");

        auto updateSelectionButtons = [&]()
        {
            const int sel = listView.SelectedIndex();
            const int count = static_cast<int>(m_store.Bookmarks().size());
            const bool hasSel = (sel >= 0 && sel < count);
            loadBtn.IsEnabled(hasSel);
            renameBox.IsEnabled(hasSel);
            renameBtn.IsEnabled(hasSel);
            upBtn.IsEnabled(hasSel && sel > 0);
            downBtn.IsEnabled(hasSel && sel + 1 < count);
            deleteBtn.IsEnabled(hasSel);
            exportBtn.IsEnabled(count > 0);
            renameBox.Text(hasSel ? winrt::hstring(m_store.Bookmarks()[static_cast<size_t>(sel)].name) : L"");
        };

        auto rebuildList = [&](int desiredSelection)
        {
            listView.Items().Clear();
            const auto& items = m_store.Bookmarks();
            emptyHint.Visibility(items.empty() ? Visibility::Visible : Visibility::Collapsed);
            listView.Visibility(items.empty() ? Visibility::Collapsed : Visibility::Visible);

            for (const auto& bm : items)
            {
                StackPanel row;
                row.Orientation(Orientation::Horizontal);
                row.Spacing(10);
                row.Padding(Thickness{ 0, 4, 0, 4 });

                if (bm.includePalette)
                {
                    auto swatch = BuildSwatchBorder(bm.state.palette.theme, 36.0, 26.0);
                    swatch.VerticalAlignment(VerticalAlignment::Center);
                    row.Children().Append(swatch);
                }

                StackPanel textCol;
                textCol.Spacing(2);
                TextBlock titleTxt;
                titleTxt.Text(bm.name);
                titleTxt.FontWeight(Microsoft::UI::Text::FontWeights::SemiBold());
                textCol.Children().Append(titleTxt);

                TextBlock subTxt;
                subTxt.Text(FormatBookmarkSubtitle(bm));
                subTxt.FontSize(11);
                if (auto sec = TryLookupBrush(L"TextFillColorSecondaryBrush")) subTxt.Foreground(sec);
                textCol.Children().Append(subTxt);

                row.Children().Append(textCol);

                ListViewItem lvItem;
                lvItem.Content(row);
                Automation::AutomationProperties::SetName(lvItem, bm.name);
                listView.Items().Append(lvItem);
            }

            if (!items.empty())
            {
                const int clamped = std::clamp(desiredSelection, 0, static_cast<int>(items.size()) - 1);
                listView.SelectedIndex(clamped);
            }
            updateSelectionButtons();
        };

        listView.SelectionChanged([&](auto&&, auto&&) { updateSelectionButtons(); });

        loadBtn.Click([&](auto&&, auto&&)
        {
            const int sel = listView.SelectedIndex();
            if (sel >= 0 && sel < static_cast<int>(m_store.Bookmarks().size()))
            {
                bookmarkToLoad = m_store.Bookmarks()[static_cast<size_t>(sel)];
                themed.dialog.Hide();
            }
        });

        auto recoverBookmarksAfterSaveFailure = [&](int fallbackSel)
        {
            m_store.LoadBookmarks();
            PopulateBookmarks(false);
            rebuildList(fallbackSel);
        };

        renameBtn.Click([&](auto&&, auto&&)
        {
            const int sel = listView.SelectedIndex();
            if (sel < 0 || sel >= static_cast<int>(m_store.Bookmarks().size())) return;
            const std::wstring newName = Mandelbrot::UserLibraryStore::TrimWide(std::wstring_view(renameBox.Text()));
            if (newName.empty())
            {
                statusText.Text(L"Bookmark name cannot be empty.");
                return;
            }
            try
            {
                const std::string id = m_store.Bookmarks()[static_cast<size_t>(sel)].id;
                if (m_store.RenameBookmark(id, newName))
                {
                    m_store.SaveBookmarks();
                    PopulateBookmarks(false);
                    rebuildList(sel);
                    statusText.Text(L"Renamed bookmark.");
                }
            }
            catch (const std::exception& ex)
            {
                recoverBookmarksAfterSaveFailure(sel);
                statusText.Text(L"Save failed: " + to_hstring(ex.what()));
            }
        });

        upBtn.Click([&](auto&&, auto&&)
        {
            const int sel = listView.SelectedIndex();
            if (sel > 0 && m_store.MoveBookmark(static_cast<size_t>(sel), static_cast<size_t>(sel - 1)))
            {
                try
                {
                    m_store.SaveBookmarks();
                    PopulateBookmarks(false);
                    rebuildList(sel - 1);
                }
                catch (const std::exception& ex)
                {
                    recoverBookmarksAfterSaveFailure(sel);
                    statusText.Text(L"Save failed: " + to_hstring(ex.what()));
                }
            }
        });

        downBtn.Click([&](auto&&, auto&&)
        {
            const int sel = listView.SelectedIndex();
            if (sel >= 0 && sel + 1 < static_cast<int>(m_store.Bookmarks().size()) &&
                m_store.MoveBookmark(static_cast<size_t>(sel), static_cast<size_t>(sel + 1)))
            {
                try
                {
                    m_store.SaveBookmarks();
                    PopulateBookmarks(false);
                    rebuildList(sel + 1);
                }
                catch (const std::exception& ex)
                {
                    recoverBookmarksAfterSaveFailure(sel);
                    statusText.Text(L"Save failed: " + to_hstring(ex.what()));
                }
            }
        });

        deleteBtn.Click([&](auto&&, auto&&)
        {
            const int sel = listView.SelectedIndex();
            if (sel < 0 || sel >= static_cast<int>(m_store.Bookmarks().size())) return;
            try
            {
                const std::string id = m_store.Bookmarks()[static_cast<size_t>(sel)].id;
                if (m_store.RemoveBookmark(id))
                {
                    m_store.SaveBookmarks();
                    PopulateBookmarks(false);
                    rebuildList(sel);
                    statusText.Text(L"Deleted bookmark.");
                }
            }
            catch (const std::exception& ex)
            {
                recoverBookmarksAfterSaveFailure(sel);
                statusText.Text(L"Delete failed: " + to_hstring(ex.what()));
            }
        });

        importBtn.Click([&](auto&&, auto&&)
        {
            const int prevSel = listView.SelectedIndex();
            try
            {
                const COMDLG_FILTERSPEC filters[]{
                    { L"Bookmark Library or View Config (*.json)", L"*.json" }
                };
                const auto path = ExportDialogController::ShowOpenFileDialog(
                    m_window.RequireWindowHandle(), filters, L"Import Bookmarks JSON");
                if (!path) return;
                const size_t added = m_store.ImportBookmarksFromFile(std::filesystem::path(*path));
                m_store.SaveBookmarks();
                PopulateBookmarks(false);
                rebuildList(static_cast<int>(m_store.Bookmarks().size()) - 1);
                statusText.Text(L"Imported " + to_hstring(static_cast<uint64_t>(added)) + L" bookmark(s).");
            }
            catch (const std::exception& ex)
            {
                recoverBookmarksAfterSaveFailure(prevSel);
                statusText.Text(L"Import failed: " + to_hstring(ex.what()));
            }
        });

        exportBtn.Click([&](auto&&, auto&&)
        {
            try
            {
                const auto path = ExportDialogController::ShowSaveFileDialog(
                    m_window.RequireWindowHandle(),
                    L"Bookmarks JSON (*.json)",
                    L"*.json",
                    L"json",
                    L"mandelbrot_bookmarks.json",
                    L"Export Bookmarks Library");
                if (!path) return;
                m_store.ExportBookmarksToFile(std::filesystem::path(*path));
                statusText.Text(L"Exported bookmarks library.");
            }
            catch (const std::exception& ex)
            {
                statusText.Text(L"Export failed: " + to_hstring(ex.what()));
            }
        });

        rebuildList(0);
        co_await themed.dialog.ShowAsync();

        if (bookmarkToLoad && !m_window.IsClosed())
        {
            ApplyUserBookmark(*bookmarkToLoad);
        }
    }

    IAsyncAction UserLibraryController::SaveCurrentPaletteAsync()
    {
        if (m_window.IsClosed() || m_window.Export().IsBlockingExportActive() || m_window.IsModalDialogOpen())
        {
            co_return;
        }

        auto lifetime = m_window.GetStrong();
        m_dialogOpen = true;
        m_window.Export().UpdateExportButtonsEnabled();
        auto guard = MakeScopeExit([this]()
        {
            m_dialogOpen = false;
            m_activeDialog = {};
            if (!m_window.IsClosed()) m_window.Export().UpdateExportButtonsEnabled();
        });

        const auto paletteSnap = m_window.Palette().SnapshotSettings();
        const auto& theme = paletteSnap.theme;

        StackPanel panel;
        panel.Spacing(10);
        panel.MinWidth(340);

        panel.Children().Append(BuildSwatchBorder(theme, 320.0, 24.0));

        TextBlock metaText;
        metaText.FontSize(12);
        if (auto sec = TryLookupBrush(L"TextFillColorSecondaryBrush")) metaText.Foreground(sec);
        metaText.Text(
            winrt::hstring(Mandelbrot::GetGradientInterpolationName(theme.Interpolation())) +
            L" \u2022 " + to_hstring(static_cast<uint64_t>(theme.Stops().size())) + L" stops");
        panel.Children().Append(metaText);

        const auto headerTemplate = TryLookupDialogHeaderTemplate();
        TextBox nameBox;
        nameBox.Header(box_value(L"Palette Name"));
        if (headerTemplate) nameBox.HeaderTemplate(headerTemplate);
        nameBox.PlaceholderText(L"Enter a name for this palette");
        const std::wstring defaultName = L"Custom Palette " + std::to_wstring(m_store.Palettes().size() + 1);
        nameBox.Text(defaultName);
        nameBox.SelectAll();
        panel.Children().Append(nameBox);

        TextBlock errorText;
        errorText.Visibility(Visibility::Collapsed);
        errorText.TextWrapping(TextWrapping::Wrap);
        if (auto errBrush = TryLookupBrush(L"StopActionForegroundBrush")) errorText.Foreground(errBrush);
        panel.Children().Append(errorText);

        auto themed = CreateThemedDialog(L"Save Palette to Library", panel, L"Save", nullptr, L"Cancel");
        auto clickRevoker = themed.dialog.PrimaryButtonClick(
            winrt::auto_revoke,
            [&](auto&&, ContentDialogButtonClickEventArgs const& args)
            {
                const std::wstring trimmed = Mandelbrot::UserLibraryStore::TrimWide(std::wstring_view(nameBox.Text()));
                if (trimmed.empty())
                {
                    errorText.Text(L"Enter a palette name.");
                    errorText.Visibility(Visibility::Visible);
                    args.Cancel(true);
                }
            });

        const auto result = co_await themed.dialog.ShowAsync();
        clickRevoker.revoke();

        if (result == ContentDialogResult::Primary && !m_window.IsClosed())
        {
            try
            {
                Mandelbrot::UserPalette pal{};
                pal.name = Mandelbrot::UserLibraryStore::TrimWide(std::wstring_view(nameBox.Text()));
                pal.stops = theme.Stops();
                pal.interpolation = theme.Interpolation();

                const auto& saved = m_store.AddPalette(std::move(pal));
                const std::string savedId = saved.id;
                const std::wstring savedName = saved.name;
                m_store.SavePalettes();

                m_window.Palette().RebuildPresetComboBox(savedId);
                if (m_window.HudTimingText())
                {
                    m_window.HudTimingText().Text(winrt::hstring(L"Saved palette: " + savedName));
                }
            }
            catch (const std::exception& ex)
            {
                m_store.LoadPalettes();
                if (!m_window.IsClosed())
                {
                    m_window.Palette().RebuildPresetComboBox();
                    if (m_window.HudTimingText())
                    {
                        m_window.HudTimingText().Text(L"Save palette failed: " + to_hstring(ex.what()));
                    }
                }
            }
        }
    }

    IAsyncAction UserLibraryController::ShowManagePalettesDialogAsync()
    {
        if (m_window.IsClosed() || m_window.Export().IsBlockingExportActive() || m_window.IsModalDialogOpen())
        {
            co_return;
        }

        auto lifetime = m_window.GetStrong();
        m_dialogOpen = true;
        m_window.Export().UpdateExportButtonsEnabled();
        auto guard = MakeScopeExit([this]()
        {
            m_dialogOpen = false;
            m_activeDialog = {};
            if (!m_window.IsClosed()) m_window.Export().UpdateExportButtonsEnabled();
        });

        StackPanel rootPanel;
        rootPanel.Spacing(10);
        rootPanel.MinWidth(440);

        TextBlock emptyHint;
        emptyHint.Text(L"No saved palettes yet. Click Save Palette or Import (.map, .ugr, .kfr, .json) to build your library.");
        emptyHint.TextWrapping(TextWrapping::Wrap);
        if (auto sec = TryLookupBrush(L"TextFillColorSecondaryBrush")) emptyHint.Foreground(sec);
        rootPanel.Children().Append(emptyHint);

        ListView listView;
        listView.Height(250);
        listView.SelectionMode(ListViewSelectionMode::Single);
        rootPanel.Children().Append(listView);

        Grid renameRow;
        renameRow.ColumnSpacing(8);
        ColumnDefinition rCol0, rCol1;
        rCol0.Width(GridLength{ 1.0, GridUnitType::Star });
        rCol1.Width(GridLength{ 0.0, GridUnitType::Auto });
        renameRow.ColumnDefinitions().Append(rCol0);
        renameRow.ColumnDefinitions().Append(rCol1);

        TextBox renameBox;
        renameBox.PlaceholderText(L"Selected palette name");
        Grid::SetColumn(renameBox, 0);
        renameRow.Children().Append(renameBox);

        Button renameBtn;
        renameBtn.Content(box_value(L"Rename"));
        Grid::SetColumn(renameBtn, 1);
        renameRow.Children().Append(renameBtn);
        rootPanel.Children().Append(renameRow);

        Grid actionRow;
        actionRow.ColumnSpacing(8);
        for (int c = 0; c < 4; ++c)
        {
            ColumnDefinition col;
            col.Width(GridLength{ 1.0, GridUnitType::Star });
            actionRow.ColumnDefinitions().Append(col);
        }
        Button applyBtn;  applyBtn.Content(box_value(L"Apply"));      applyBtn.HorizontalAlignment(HorizontalAlignment::Stretch);  Grid::SetColumn(applyBtn, 0);
        Button upBtn;     upBtn.Content(box_value(L"Move Up"));       upBtn.HorizontalAlignment(HorizontalAlignment::Stretch);     Grid::SetColumn(upBtn, 1);
        Button downBtn;   downBtn.Content(box_value(L"Move Down"));   downBtn.HorizontalAlignment(HorizontalAlignment::Stretch);   Grid::SetColumn(downBtn, 2);
        Button deleteBtn; deleteBtn.Content(box_value(L"Delete"));    deleteBtn.HorizontalAlignment(HorizontalAlignment::Stretch); Grid::SetColumn(deleteBtn, 3);
        actionRow.Children().Append(applyBtn);
        actionRow.Children().Append(upBtn);
        actionRow.Children().Append(downBtn);
        actionRow.Children().Append(deleteBtn);
        rootPanel.Children().Append(actionRow);

        Grid ioRow;
        ioRow.ColumnSpacing(8);
        for (int c = 0; c < 2; ++c)
        {
            ColumnDefinition col;
            col.Width(GridLength{ 1.0, GridUnitType::Star });
            ioRow.ColumnDefinitions().Append(col);
        }
        Button importBtn; importBtn.Content(box_value(L"Import Palettes...")); importBtn.HorizontalAlignment(HorizontalAlignment::Stretch); Grid::SetColumn(importBtn, 0);
        Button exportBtn; exportBtn.Content(box_value(L"Export JSON..."));     exportBtn.HorizontalAlignment(HorizontalAlignment::Stretch); Grid::SetColumn(exportBtn, 1);
        ioRow.Children().Append(importBtn);
        ioRow.Children().Append(exportBtn);
        rootPanel.Children().Append(ioRow);

        TextBlock statusText;
        statusText.FontSize(12);
        statusText.TextWrapping(TextWrapping::Wrap);
        if (auto sec = TryLookupBrush(L"TextFillColorSecondaryBrush")) statusText.Foreground(sec);
        rootPanel.Children().Append(statusText);

        auto themed = CreateThemedDialog(L"Manage Palette Library", rootPanel, nullptr, nullptr, L"Close");

        auto updateSelectionButtons = [&]()
        {
            const int sel = listView.SelectedIndex();
            const int count = static_cast<int>(m_store.Palettes().size());
            const bool hasSel = (sel >= 0 && sel < count);
            applyBtn.IsEnabled(hasSel);
            renameBox.IsEnabled(hasSel);
            renameBtn.IsEnabled(hasSel);
            upBtn.IsEnabled(hasSel && sel > 0);
            downBtn.IsEnabled(hasSel && sel + 1 < count);
            deleteBtn.IsEnabled(hasSel);
            exportBtn.IsEnabled(count > 0);
            renameBox.Text(hasSel ? winrt::hstring(m_store.Palettes()[static_cast<size_t>(sel)].name) : L"");
        };

        auto rebuildList = [&](int desiredSelection)
        {
            listView.Items().Clear();
            const auto& items = m_store.Palettes();
            emptyHint.Visibility(items.empty() ? Visibility::Visible : Visibility::Collapsed);
            listView.Visibility(items.empty() ? Visibility::Collapsed : Visibility::Visible);

            for (const auto& pal : items)
            {
                StackPanel row;
                row.Orientation(Orientation::Horizontal);
                row.Spacing(10);
                row.Padding(Thickness{ 0, 4, 0, 4 });

                auto swatch = BuildSwatchBorder(BuildThemeFromPalette(pal), 88.0, 20.0);
                swatch.VerticalAlignment(VerticalAlignment::Center);
                row.Children().Append(swatch);

                StackPanel textCol;
                textCol.Spacing(1);
                TextBlock titleTxt;
                titleTxt.Text(pal.name);
                titleTxt.FontWeight(Microsoft::UI::Text::FontWeights::SemiBold());
                textCol.Children().Append(titleTxt);

                TextBlock subTxt;
                subTxt.Text(
                    winrt::hstring(Mandelbrot::GetGradientInterpolationName(pal.interpolation)) +
                    L" \u2022 " + to_hstring(static_cast<uint64_t>(pal.stops.size())) + L" stops");
                subTxt.FontSize(11);
                if (auto sec = TryLookupBrush(L"TextFillColorSecondaryBrush")) subTxt.Foreground(sec);
                textCol.Children().Append(subTxt);

                row.Children().Append(textCol);

                ListViewItem lvItem;
                lvItem.Content(row);
                Automation::AutomationProperties::SetName(lvItem, pal.name);
                listView.Items().Append(lvItem);
            }

            if (!items.empty())
            {
                const int clamped = std::clamp(desiredSelection, 0, static_cast<int>(items.size()) - 1);
                listView.SelectedIndex(clamped);
            }
            updateSelectionButtons();
        };

        listView.SelectionChanged([&](auto&&, auto&&) { updateSelectionButtons(); });

        applyBtn.Click([&](auto&&, auto&&)
        {
            const int sel = listView.SelectedIndex();
            if (sel < 0 || sel >= static_cast<int>(m_store.Palettes().size())) return;
            const auto pal = m_store.Palettes()[static_cast<size_t>(sel)];
            m_window.Palette().ApplyCustomPalette(pal.stops, pal.interpolation, pal.id);
            statusText.Text(winrt::hstring(L"Applied palette: " + pal.name));
        });

        auto recoverPalettesAfterSaveFailure = [&](int fallbackSel)
        {
            m_store.LoadPalettes();
            m_window.Palette().RebuildPresetComboBox();
            rebuildList(fallbackSel);
        };

        renameBtn.Click([&](auto&&, auto&&)
        {
            const int sel = listView.SelectedIndex();
            if (sel < 0 || sel >= static_cast<int>(m_store.Palettes().size())) return;
            const std::wstring newName = Mandelbrot::UserLibraryStore::TrimWide(std::wstring_view(renameBox.Text()));
            if (newName.empty())
            {
                statusText.Text(L"Palette name cannot be empty.");
                return;
            }
            try
            {
                const std::string id = m_store.Palettes()[static_cast<size_t>(sel)].id;
                if (m_store.RenamePalette(id, newName))
                {
                    m_store.SavePalettes();
                    m_window.Palette().RebuildPresetComboBox();
                    rebuildList(sel);
                    statusText.Text(L"Renamed palette.");
                }
            }
            catch (const std::exception& ex)
            {
                recoverPalettesAfterSaveFailure(sel);
                statusText.Text(L"Rename failed: " + to_hstring(ex.what()));
            }
        });

        upBtn.Click([&](auto&&, auto&&)
        {
            const int sel = listView.SelectedIndex();
            if (sel > 0 && m_store.MovePalette(static_cast<size_t>(sel), static_cast<size_t>(sel - 1)))
            {
                try
                {
                    m_store.SavePalettes();
                    m_window.Palette().RebuildPresetComboBox();
                    rebuildList(sel - 1);
                }
                catch (const std::exception& ex)
                {
                    recoverPalettesAfterSaveFailure(sel);
                    statusText.Text(L"Save failed: " + to_hstring(ex.what()));
                }
            }
        });

        downBtn.Click([&](auto&&, auto&&)
        {
            const int sel = listView.SelectedIndex();
            if (sel >= 0 && sel + 1 < static_cast<int>(m_store.Palettes().size()) &&
                m_store.MovePalette(static_cast<size_t>(sel), static_cast<size_t>(sel + 1)))
            {
                try
                {
                    m_store.SavePalettes();
                    m_window.Palette().RebuildPresetComboBox();
                    rebuildList(sel + 1);
                }
                catch (const std::exception& ex)
                {
                    recoverPalettesAfterSaveFailure(sel);
                    statusText.Text(L"Save failed: " + to_hstring(ex.what()));
                }
            }
        });

        deleteBtn.Click([&](auto&&, auto&&)
        {
            const int sel = listView.SelectedIndex();
            if (sel < 0 || sel >= static_cast<int>(m_store.Palettes().size())) return;
            try
            {
                const std::string id = m_store.Palettes()[static_cast<size_t>(sel)].id;
                if (m_store.RemovePalette(id))
                {
                    m_store.SavePalettes();
                    m_window.Palette().RebuildPresetComboBox();
                    rebuildList(sel);
                    statusText.Text(L"Deleted palette.");
                }
            }
            catch (const std::exception& ex)
            {
                recoverPalettesAfterSaveFailure(sel);
                statusText.Text(L"Delete failed: " + to_hstring(ex.what()));
            }
        });

        importBtn.Click([&](auto&&, auto&&)
        {
            const int prevSel = listView.SelectedIndex();
            try
            {
                const COMDLG_FILTERSPEC filters[]{
                    { L"All Palette Files (*.json;*.map;*.ugr;*.upr;*.kfr;*.kfp)", L"*.json;*.map;*.ugr;*.upr;*.kfr;*.kfp" },
                    { L"Palette Library JSON (*.json)", L"*.json" },
                    { L"Fractal Palettes (*.map;*.ugr;*.upr;*.kfr;*.kfp)", L"*.map;*.ugr;*.upr;*.kfr;*.kfp" }
                };
                const auto path = ExportDialogController::ShowOpenFileDialog(
                    m_window.RequireWindowHandle(), filters, L"Import Palettes into Library");
                if (!path) return;
                const std::filesystem::path fsPath(*path);
                size_t added = 0;
                if (LowercaseExtension(fsPath) == L".json")
                {
                    added = m_store.ImportPalettesFromFile(fsPath);
                }
                else
                {
                    const auto imported = Mandelbrot::LoadExternalPalettesFromFile(fsPath);
                    for (const auto& item : imported)
                    {
                        Mandelbrot::UserPalette up{};
                        up.name = item.name;
                        up.stops = item.stops;
                        up.interpolation = item.interpolation;
                        m_store.AddPalette(std::move(up));
                        ++added;
                    }
                }
                m_store.SavePalettes();
                m_window.Palette().RebuildPresetComboBox();
                rebuildList(static_cast<int>(m_store.Palettes().size()) - 1);
                statusText.Text(L"Imported " + to_hstring(static_cast<uint64_t>(added)) + L" palette(s).");
            }
            catch (const std::exception& ex)
            {
                recoverPalettesAfterSaveFailure(prevSel);
                statusText.Text(L"Import failed: " + to_hstring(ex.what()));
            }
        });

        exportBtn.Click([&](auto&&, auto&&)
        {
            try
            {
                const auto path = ExportDialogController::ShowSaveFileDialog(
                    m_window.RequireWindowHandle(),
                    L"Palettes JSON (*.json)",
                    L"*.json",
                    L"json",
                    L"mandelbrot_palettes.json",
                    L"Export Palette Library");
                if (!path) return;
                m_store.ExportPalettesToFile(std::filesystem::path(*path));
                statusText.Text(L"Exported palette library.");
            }
            catch (const std::exception& ex)
            {
                statusText.Text(L"Export failed: " + to_hstring(ex.what()));
            }
        });

        rebuildList(0);
        co_await themed.dialog.ShowAsync();
    }

    IAsyncAction UserLibraryController::ShowMultiPalettePickerAsync(
        std::vector<Mandelbrot::ImportedPalette> palettes)
    {
        if (palettes.empty() || m_window.IsClosed()) co_return;

        StackPanel panel;
        panel.Spacing(10);
        panel.MinWidth(420);

        TextBlock intro;
        intro.Text(
            L"Found " + to_hstring(static_cast<uint64_t>(palettes.size())) +
            L" palettes. Choose one to apply immediately, or import all into your palette library.");
        intro.TextWrapping(TextWrapping::Wrap);
        panel.Children().Append(intro);

        ListView listView;
        listView.Height(260);
        listView.SelectionMode(ListViewSelectionMode::Single);
        for (const auto& pal : palettes)
        {
            StackPanel row;
            row.Orientation(Orientation::Horizontal);
            row.Spacing(10);
            row.Padding(Thickness{ 0, 3, 0, 3 });

            auto swatch = BuildSwatchBorder(BuildThemeFromImported(pal), 76.0, 18.0);
            swatch.VerticalAlignment(VerticalAlignment::Center);
            row.Children().Append(swatch);

            TextBlock label;
            label.Text(pal.name);
            label.VerticalAlignment(VerticalAlignment::Center);
            row.Children().Append(label);

            ListViewItem item;
            item.Content(row);
            Automation::AutomationProperties::SetName(item, pal.name);
            listView.Items().Append(item);
        }
        listView.SelectedIndex(0);
        panel.Children().Append(listView);

        auto themed = CreateThemedDialog(
            L"Import Palette Collection",
            panel,
            L"Apply Selected",
            L"Import All to Library",
            L"Cancel");

        const auto res = co_await themed.dialog.ShowAsync();
        if (m_window.IsClosed()) co_return;

        if (res == ContentDialogResult::Primary)
        {
            const int sel = std::clamp(listView.SelectedIndex(), 0, static_cast<int>(palettes.size()) - 1);
            const auto& chosen = palettes[static_cast<size_t>(sel)];
            m_window.Palette().ApplyCustomPalette(chosen.stops, chosen.interpolation);
            if (m_window.HudTimingText())
            {
                m_window.HudTimingText().Text(winrt::hstring(L"Applied palette: " + chosen.name));
            }
        }
        else if (res == ContentDialogResult::Secondary)
        {
            try
            {
                const int sel = std::clamp(listView.SelectedIndex(), 0, static_cast<int>(palettes.size()) - 1);
                std::string chosenAddedId;
                for (size_t i = 0; i < palettes.size(); ++i)
                {
                    const auto& item = palettes[i];
                    Mandelbrot::UserPalette up{};
                    up.name = item.name;
                    up.stops = item.stops;
                    up.interpolation = item.interpolation;
                    const auto& added = m_store.AddPalette(std::move(up));
                    if (static_cast<int>(i) == sel) chosenAddedId = added.id;
                }
                m_store.SavePalettes();
                const auto& chosen = palettes[static_cast<size_t>(sel)];
                m_window.Palette().RebuildPresetComboBox();
                m_window.Palette().ApplyCustomPalette(chosen.stops, chosen.interpolation, chosenAddedId);
                if (m_window.HudTimingText())
                {
                    m_window.HudTimingText().Text(
                        L"Imported " + to_hstring(static_cast<uint64_t>(palettes.size())) +
                        L" palettes to library.");
                }
            }
            catch (...)
            {
                m_store.LoadPalettes();
                if (!m_window.IsClosed()) m_window.Palette().RebuildPresetComboBox();
                throw;
            }
        }
    }

    IAsyncAction UserLibraryController::ImportExternalPaletteFromPathAsync(std::wstring path)
    {
        if (path.empty() || m_window.IsClosed() || m_window.Export().IsBlockingExportActive() || m_window.IsModalDialogOpen())
        {
            co_return;
        }

        auto lifetime = m_window.GetStrong();
        m_dialogOpen = true;
        m_window.Export().UpdateExportButtonsEnabled();
        auto guard = MakeScopeExit([this]()
        {
            m_dialogOpen = false;
            m_activeDialog = {};
            if (!m_window.IsClosed()) m_window.Export().UpdateExportButtonsEnabled();
        });

        try
        {
            const std::filesystem::path fsPath(path);
            const std::wstring ext = LowercaseExtension(fsPath);
            std::vector<Mandelbrot::ImportedPalette> loaded;
            std::exception_ptr parseErr;

            {
                winrt::apartment_context uiThread;
                co_await winrt::resume_background();
                try
                {
                    if (ext == L".json")
                    {
                        std::ifstream in(fsPath, std::ios::binary);
                        if (!in) throw std::runtime_error("Cannot open palette JSON file.");
                        in.seekg(0, std::ios::end);
                        const std::streamoff sz = in.tellg();
                        if (sz <= 0 || static_cast<uint64_t>(sz) > static_cast<uint64_t>(Mandelbrot::kMaxUserLibraryFileBytes))
                            throw std::invalid_argument("Palette JSON file is empty or too large.");
                        std::string bytes(static_cast<size_t>(sz), '\0');
                        in.seekg(0, std::ios::beg);
                        if (!in.read(bytes.data(), static_cast<std::streamsize>(sz)))
                            throw std::runtime_error("Failed reading palette JSON file.");
                        const auto parsed = Mandelbrot::UserLibraryStore::ParsePalettesJson(bytes);
                        loaded.reserve(parsed.size());
                        for (const auto& up : parsed)
                        {
                            loaded.push_back(Mandelbrot::ImportedPalette{ up.name, up.stops, up.interpolation });
                        }
                    }
                    else
                    {
                        loaded = Mandelbrot::LoadExternalPalettesFromFile(fsPath);
                    }
                }
                catch (...)
                {
                    parseErr = std::current_exception();
                }
                co_await uiThread;
            }

            if (parseErr) std::rethrow_exception(parseErr);
            if (m_window.IsClosed() || m_window.Export().IsBlockingExportActive()) co_return;
            if (loaded.empty())
            {
                throw std::invalid_argument("No palettes found in file.");
            }

            if (loaded.size() == 1)
            {
                m_window.Palette().ApplyCustomPalette(loaded[0].stops, loaded[0].interpolation);
                if (m_window.HudTimingText())
                {
                    m_window.HudTimingText().Text(winrt::hstring(L"Imported palette: " + loaded[0].name));
                }
            }
            else
            {
                co_await ShowMultiPalettePickerAsync(std::move(loaded));
            }
        }
        catch (const winrt::hresult_error& error)
        {
            if (!m_window.IsClosed() && m_window.HudTimingText())
            {
                m_window.HudTimingText().Text(L"Palette import failed: " + error.message());
            }
        }
        catch (const std::exception& error)
        {
            if (!m_window.IsClosed() && m_window.HudTimingText())
            {
                m_window.HudTimingText().Text(L"Palette import failed: " + to_hstring(error.what()));
            }
        }
        catch (...)
        {
            if (!m_window.IsClosed() && m_window.HudTimingText())
            {
                m_window.HudTimingText().Text(L"Palette import failed due to an unexpected error.");
            }
        }
    }

    IAsyncAction UserLibraryController::ImportExternalPaletteDialogAsync()
    {
        if (m_window.IsClosed() || m_window.Export().IsBlockingExportActive() || m_window.IsModalDialogOpen())
        {
            co_return;
        }

        auto lifetime = m_window.GetStrong();
        std::optional<std::wstring> selectedPath;
        {
            m_dialogOpen = true;
            m_window.Export().UpdateExportButtonsEnabled();
            auto pickerGuard = MakeScopeExit([this]()
            {
                m_dialogOpen = false;
                if (!m_window.IsClosed()) m_window.Export().UpdateExportButtonsEnabled();
            });

            try
            {
                const COMDLG_FILTERSPEC filters[]{
                    { L"All Palette Files (*.map;*.ugr;*.upr;*.kfr;*.kfp;*.json)", L"*.map;*.ugr;*.upr;*.kfr;*.kfp;*.json" },
                    { L"Fractint Palette (*.map)", L"*.map" },
                    { L"Ultra Fractal Gradient (*.ugr;*.upr)", L"*.ugr;*.upr" },
                    { L"Kalles Fraktaler Palette (*.kfr;*.kfp)", L"*.kfr;*.kfp" },
                    { L"Palette Library JSON (*.json)", L"*.json" }
                };
                selectedPath = ExportDialogController::ShowOpenFileDialog(
                    m_window.RequireWindowHandle(),
                    filters,
                    L"Import Palette File");
            }
            catch (const winrt::hresult_error& error)
            {
                if (!m_window.IsClosed() && m_window.HudTimingText())
                {
                    m_window.HudTimingText().Text(L"Palette import failed: " + error.message());
                }
                co_return;
            }
            catch (const std::exception& error)
            {
                if (!m_window.IsClosed() && m_window.HudTimingText())
                {
                    m_window.HudTimingText().Text(L"Palette import failed: " + to_hstring(error.what()));
                }
                co_return;
            }
        }

        if (selectedPath && !m_window.IsClosed())
        {
            co_await ImportExternalPaletteFromPathAsync(std::move(*selectedPath));
        }
    }
}
