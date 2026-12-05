#include "pch.h"
#include "ViewportInteractionHelper.h"

#include <cstring>
#include <iomanip>
#include <limits>
#include <sstream>

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Media::Imaging;

namespace winrt::MandelbrotViewer::implementation
{
    winrt::hstring FormatFloat(double val, int precision)
    {
        std::wostringstream ss;
        ss << std::fixed << std::setprecision(precision) << val;
        return winrt::hstring(ss.str());
    }

    winrt::hstring FormatCoordinate(double val)
    {
        std::wostringstream ss;
        ss << (val >= 0.0 ? L"+" : L"") << std::fixed << std::setprecision(8) << val;
        return winrt::hstring(ss.str());
    }

    winrt::hstring FormatZoom(double zoom)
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

    bool UploadPixelsToWriteableBitmap(
        WriteableBitmap const& bitmap,
        const uint32_t* pixels,
        size_t pixelCount)
    {
        if (!bitmap || !pixels || pixelCount == 0) return false;
        const int width = bitmap.PixelWidth();
        const int height = bitmap.PixelHeight();
        if (width <= 0 || height <= 0) return false;
        const size_t totalPixels = static_cast<size_t>(width) * static_cast<size_t>(height);
        if (pixelCount < totalPixels) return false;

        return WriteWriteableBitmapPixels(bitmap, [pixels](uint32_t* dest, size_t count)
        {
            std::memcpy(dest, pixels, count * sizeof(uint32_t));
        });
    }

    bool UploadPixelsToWriteableBitmap(
        WriteableBitmap const& bitmap,
        const std::vector<uint32_t>& pixels)
    {
        return UploadPixelsToWriteableBitmap(bitmap, pixels.data(), pixels.size());
    }

    std::vector<uint8_t> ReadWriteableBitmapSnapshot(
        WriteableBitmap const& bitmap,
        const Mandelbrot::MandelbrotConfig& frame,
        const Mandelbrot::MandelbrotConfig& view)
    {
        if (!bitmap || frame.width <= 0 || frame.height <= 0)
        {
            throw winrt::hresult_error(E_FAIL, L"Unable to read the viewport image.");
        }
        const int pixelWidth = bitmap.PixelWidth();
        const int pixelHeight = bitmap.PixelHeight();
        if (pixelWidth <= 0 || pixelHeight <= 0 ||
            pixelWidth != frame.width || pixelHeight != frame.height)
        {
            throw winrt::hresult_error(E_FAIL, L"Unable to read the viewport image.");
        }

        const size_t widthSize = static_cast<size_t>(pixelWidth);
        const size_t heightSize = static_cast<size_t>(pixelHeight);
        if (widthSize > (std::numeric_limits<size_t>::max() / sizeof(uint32_t)) / heightSize)
        {
            throw winrt::hresult_error(E_FAIL, L"Unable to read the viewport image.");
        }
        const size_t requiredBytes = widthSize * heightSize * sizeof(uint32_t);

        auto buffer = bitmap.PixelBuffer();
        if (!buffer || static_cast<size_t>(buffer.Capacity()) < requiredBytes)
        {
            throw winrt::hresult_error(E_FAIL, L"Unable to read the viewport image.");
        }

        auto byteAccess = buffer.as<::Windows::Storage::Streams::IBufferByteAccess>();
        uint8_t* pRaw = nullptr;
        winrt::check_hresult(byteAccess->Buffer(&pRaw));
        if (!pRaw)
        {
            throw winrt::hresult_error(E_FAIL, L"Unable to read the viewport image.");
        }
        return Mandelbrot::SnapshotViewport(pRaw, frame, view);
    }

    void ApplyViewportClip(UIElement const& surface, float dipWidth, float dipHeight)
    {
        if (!surface) return;
        auto clip = Media::RectangleGeometry();
        clip.Rect(winrt::Windows::Foundation::Rect{ 0.0f, 0.0f, dipWidth, dipHeight });
        surface.Clip(clip);
    }

    bool BeginViewportDrag(
        ViewportDragState& state,
        UIElement const& surface,
        Input::PointerRoutedEventArgs const& e,
        const Mandelbrot::MandelbrotConfig& config,
        std::function<void()> onBeforeCapture)
    {
        const auto point = e.GetCurrentPoint(surface);
        if (state.isDragging || !point.Properties().IsLeftButtonPressed()) return false;
        if (onBeforeCapture)
        {
            onBeforeCapture();
        }
        if (!surface.CapturePointer(e.Pointer())) return false;

        state.isDragging = true;
        state.hasMoved = false;
        state.pointerId = e.Pointer().PointerId();
        state.startDipPoint = point.Position();
        state.startCenterX = config.hpCenterX;
        state.startCenterY = config.hpCenterY;
        e.Handled(true);
        return true;
    }

    DragMoveResult UpdateViewportDrag(
        ViewportDragState& state,
        UIElement const& surface,
        Input::PointerRoutedEventArgs const& e,
        Mandelbrot::MandelbrotConfig& config,
        double rasterScale,
        double deadzoneDipSquared)
    {
        if (!state.isDragging || e.Pointer().PointerId() != state.pointerId ||
            config.width <= 0 || config.height <= 0)
        {
            return {};
        }

        const auto currentPoint = e.GetCurrentPoint(surface).Position();
        const double dipDx = static_cast<double>(currentPoint.X) - static_cast<double>(state.startDipPoint.X);
        const double dipDy = static_cast<double>(currentPoint.Y) - static_cast<double>(state.startDipPoint.Y);

        if (deadzoneDipSquared > 0.0)
        {
            if (!state.hasMoved && (dipDx * dipDx + dipDy * dipDy) < deadzoneDipSquared)
            {
                return {};
            }
        }
        else if (dipDx == 0.0 && dipDy == 0.0 &&
            config.hpCenterX == state.startCenterX && config.hpCenterY == state.startCenterY)
        {
            return {};
        }

        state.hasMoved = true;
        const double physDx = Mandelbrot::DipDeltaToPhysical(dipDx, rasterScale);
        const double physDy = Mandelbrot::DipDeltaToPhysical(dipDy, rasterScale);
        Mandelbrot::MandelbrotEngine::PanViewport(
            config, state.startCenterX, state.startCenterY, physDx, physDy);
        return { true, physDx, physDy };
    }

    DragReleaseResult EndViewportDrag(
        ViewportDragState& state,
        UIElement const& surface,
        Input::PointerRoutedEventArgs const& e)
    {
        if (!state.isDragging || e.Pointer().PointerId() != state.pointerId)
        {
            return {};
        }

        const auto point = e.GetCurrentPoint(surface);
        const bool isLeftRelease =
            point.Properties().PointerUpdateKind() == Microsoft::UI::Input::PointerUpdateKind::LeftButtonReleased;
        const bool hasMoved = state.hasMoved;
        const bool wasClick = !hasMoved && isLeftRelease;

        state.isDragging = false;
        state.hasMoved = false;
        surface.ReleasePointerCapture(e.Pointer());
        return { true, wasClick, hasMoved, point.Position() };
    }

    bool ComputeWheelZoom(
        UIElement const& surface,
        Input::PointerRoutedEventArgs const& e,
        double rasterScale,
        double& outFactor,
        double& outPivotPx,
        double& outPivotPy)
    {
        const auto point = e.GetCurrentPoint(surface);
        const int delta = point.Properties().MouseWheelDelta();
        if (delta == 0) return false;

        outFactor = (delta > 0) ? 1.25 : 0.8;
        outPivotPx = Mandelbrot::DipCanvasToPhysicalPixelCenter(point.Position().X, rasterScale);
        outPivotPy = Mandelbrot::DipCanvasToPhysicalPixelCenter(point.Position().Y, rasterScale);
        e.Handled(true);
        return true;
    }

    void ComputeDoubleTapZoom(
        UIElement const& surface,
        Input::DoubleTappedRoutedEventArgs const& e,
        double rasterScale,
        double& outPivotPx,
        double& outPivotPy)
    {
        const auto pos = e.GetPosition(surface);
        outPivotPx = Mandelbrot::DipCanvasToPhysicalPixelCenter(pos.X, rasterScale);
        outPivotPy = Mandelbrot::DipCanvasToPhysicalPixelCenter(pos.Y, rasterScale);
    }

    std::pair<double, double> ViewportCenterPivot(int pixelWidth, int pixelHeight) noexcept
    {
        return {
            (static_cast<double>(pixelWidth) - 1.0) * 0.5,
            (static_cast<double>(pixelHeight) - 1.0) * 0.5
        };
    }
}
