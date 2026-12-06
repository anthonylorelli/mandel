#pragma once

#include "ColorTheme.h"
#include "FramePresentation.h"
#include "MandelbrotEngine.h"

#include <robuffer.h>
#include <winrt/Microsoft.UI.Input.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <type_traits>
#include <utility>
#include <vector>

namespace winrt::MandelbrotViewer::implementation
{
    struct ScopedEventSuppress
    {
        int& depth;
        explicit ScopedEventSuppress(int& d) noexcept : depth(d) { ++depth; }
        ~ScopedEventSuppress() noexcept { --depth; }
        ScopedEventSuppress(const ScopedEventSuppress&) = delete;
        ScopedEventSuppress& operator=(const ScopedEventSuppress&) = delete;
    };

    template <typename Fn>
    struct ScopeExit
    {
        Fn fn;
        bool active{ true };

        explicit ScopeExit(Fn f) noexcept(std::is_nothrow_move_constructible_v<Fn>)
            : fn(std::move(f))
        {
        }

        ~ScopeExit() noexcept
        {
            if (active)
            {
                try { fn(); }
                catch (...) {}
            }
        }

        ScopeExit(const ScopeExit&) = delete;
        ScopeExit& operator=(const ScopeExit&) = delete;
    };

    template <typename Fn>
    ScopeExit<std::decay_t<Fn>> MakeScopeExit(Fn&& fn)
    {
        return ScopeExit<std::decay_t<Fn>>(std::forward<Fn>(fn));
    }

    struct ViewportDragState
    {
        bool isDragging{ false };
        bool hasMoved{ false };
        uint32_t pointerId{ 0 };
        winrt::Windows::Foundation::Point startDipPoint{ 0.0f, 0.0f };
        Mandelbrot::BigFloat startCenterX{ -0.75 };
        Mandelbrot::BigFloat startCenterY{ 0.0 };

        void Reset() noexcept
        {
            isDragging = false;
            hasMoved = false;
            pointerId = 0;
        }
    };

    struct DragMoveResult
    {
        bool moved{ false };
        double deltaPhysicalX{ 0.0 };
        double deltaPhysicalY{ 0.0 };
    };

    struct DragReleaseResult
    {
        bool wasDragging{ false };
        bool wasClick{ false };
        bool hasMoved{ false };
        winrt::Windows::Foundation::Point dipPosition{ 0.0f, 0.0f };
    };

    // Shared UI numeric formatters.
    winrt::hstring FormatFloat(double val, int precision = 2);
    winrt::hstring FormatCoordinate(double val);
    winrt::hstring FormatZoom(double zoom);

    // Centralized WriteableBitmap IBufferByteAccess pixel I/O.
    template <typename Fn>
    bool WriteWriteableBitmapPixels(
        winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap const& bitmap,
        Fn&& writer)
    {
        if (!bitmap) return false;
        const int width = bitmap.PixelWidth();
        const int height = bitmap.PixelHeight();
        if (width <= 0 || height <= 0) return false;

        const size_t totalPixels = static_cast<size_t>(width) * static_cast<size_t>(height);
        auto buffer = bitmap.PixelBuffer();
        if (!buffer || static_cast<size_t>(buffer.Capacity()) < totalPixels * sizeof(uint32_t)) return false;

        auto byteAccess = buffer.as<::Windows::Storage::Streams::IBufferByteAccess>();
        uint8_t* pRawBytes = nullptr;
        if (FAILED(byteAccess->Buffer(&pRawBytes)) || !pRawBytes) return false;

        writer(reinterpret_cast<uint32_t*>(pRawBytes), totalPixels);
        bitmap.Invalidate();
        return true;
    }

    inline winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap CreatePaletteSwatchBitmap(
        const Mandelbrot::ColorTheme& theme,
        int width = 44)
    {
        const int safeWidth = std::max(2, width);
        winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap bitmap(safeWidth, 1);
        WriteWriteableBitmapPixels(bitmap, [&](uint32_t* pixels, size_t count)
        {
            theme.GeneratePreview(pixels, count);
        });
        return bitmap;
    }

    bool UploadPixelsToWriteableBitmap(
        winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap const& bitmap,
        const uint32_t* pixels,
        size_t pixelCount);

    bool UploadPixelsToWriteableBitmap(
        winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap const& bitmap,
        const std::vector<uint32_t>& pixels);

    std::vector<uint8_t> ReadWriteableBitmapSnapshot(
        winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap const& bitmap,
        const Mandelbrot::MandelbrotConfig& frame,
        const Mandelbrot::MandelbrotConfig& view);

    // Shared Main & Julia viewport pointer interaction helpers (DIP -> physical pixels).
    void ApplyViewportClip(
        winrt::Microsoft::UI::Xaml::UIElement const& surface,
        float dipWidth,
        float dipHeight);

    bool BeginViewportDrag(
        ViewportDragState& state,
        winrt::Microsoft::UI::Xaml::UIElement const& surface,
        winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& e,
        const Mandelbrot::MandelbrotConfig& config,
        std::function<void()> onBeforeCapture = nullptr);

    DragMoveResult UpdateViewportDrag(
        ViewportDragState& state,
        winrt::Microsoft::UI::Xaml::UIElement const& surface,
        winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& e,
        Mandelbrot::MandelbrotConfig& config,
        double rasterScale,
        double deadzoneDipSquared = 0.0);

    DragReleaseResult EndViewportDrag(
        ViewportDragState& state,
        winrt::Microsoft::UI::Xaml::UIElement const& surface,
        winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& e);

    bool ComputeWheelZoom(
        winrt::Microsoft::UI::Xaml::UIElement const& surface,
        winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& e,
        double rasterScale,
        double& outFactor,
        double& outPivotPx,
        double& outPivotPy);

    void ComputeDoubleTapZoom(
        winrt::Microsoft::UI::Xaml::UIElement const& surface,
        winrt::Microsoft::UI::Xaml::Input::DoubleTappedRoutedEventArgs const& e,
        double rasterScale,
        double& outPivotPx,
        double& outPivotPy);

    std::pair<double, double> ViewportCenterPivot(int pixelWidth, int pixelHeight) noexcept;
}
