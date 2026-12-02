#pragma once
#include "ColorTheme.h"
#include "MandelbrotEngine.h"
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace Mandelbrot
{
    struct RenderColorRequest
    {
        ColorTheme theme;
        float frequency{ 1.0f };
        float phaseOffset{ 0.0f };
        bool invert{ false };
        uint32_t interiorColor{ 0xFF000000 };
        DirectionalLightingParams lighting{};
        bool histogramEqualize{ false };
        bool fastLiveSubpixels{ false };
        uint64_t paletteVersion{ 0 };
    };

    struct RenderResult
    {
        MandelbrotConfig config;
        uint64_t requestId{};
        double elapsedMs{};
        double colorElapsedMs{};
        bool hasColoredPixels{ false };
        uint64_t paletteVersion{};
        std::exception_ptr error;
    };

    // One worker owns the engine and its reference-orbit cache. The caller owns the displayed
    // iteration and pixel buffers; TakeCompleted exchanges them with the worker's back buffers.
    class BackgroundRenderer
    {
    public:
        using NotifyReady = std::function<void()>;
        using Compute = std::function<double(const MandelbrotConfig&, std::vector<float>&, const std::atomic<bool>*)>;

        explicit BackgroundRenderer(
            NotifyReady notify,
            Compute compute = {},
            ExecutionMode executionMode = ExecutionMode::Automatic,
            bool allowSoftwareGpu = false);
        ~BackgroundRenderer();
        BackgroundRenderer(const BackgroundRenderer&) = delete;
        BackgroundRenderer& operator=(const BackgroundRenderer&) = delete;

        // Animation replaces the single pending request without aborting useful work.
        // A view change also cancels the active request and invalidates unpublished results.
        uint64_t Submit(
            const MandelbrotConfig& config,
            bool supersede = true,
            std::shared_ptr<const RenderColorRequest> color = {});
        // An optional presentation predicate can discard frames that no longer cover the
        // visible camera. It runs under the worker lock and must not call back into this object.
        std::optional<RenderResult> TakeCompleted(std::vector<float>& displayedIterations,
            const std::function<bool(const RenderResult&)>& accept = {},
            std::vector<SubpixelSamples>* displayedSamples = nullptr,
            std::vector<uint32_t>* displayedPixels = nullptr);
        void SetReferenceAnchor(const BigFloat& targetX, const BigFloat& targetY);
        void ClearReferenceAnchor();
        double ActiveRenderElapsedMs() const;
        bool IsGpuAvailable() const noexcept;
        void Cancel();
        void Stop();

    private:
        struct Request
        {
            MandelbrotConfig config;
            uint64_t id{};
            uint64_t generation{};
            std::shared_ptr<const RenderColorRequest> color;
        };
        struct Completed
        {
            RenderResult result;
            std::vector<float> iterations;
            std::vector<SubpixelSamples> samples;
            std::vector<uint32_t> pixels;
        };
        void DiscardCompletedLocked() noexcept;
        void Run();

        NotifyReady m_notify;
        Compute m_compute;
        MandelbrotEngine m_engine;
        mutable std::mutex m_mutex;
        std::condition_variable m_wake;
        std::optional<Request> m_pending;
        std::optional<Completed> m_completed;
        std::vector<float> m_workBuffer;
        std::vector<SubpixelSamples> m_workSamples;
        std::vector<uint32_t> m_workPixels;
        std::atomic<bool> m_cancel{ false };
        std::atomic<bool> m_gpuAvailable{ false };
        uint64_t m_generation{};
        uint64_t m_nextId{};
        bool m_active{ false };
        std::chrono::steady_clock::time_point m_activeStart{};
        bool m_anchorDirty{ false };
        bool m_hasAnchor{ false };
        BigFloat m_anchorX{};
        BigFloat m_anchorY{};
        bool m_stopping{ false };
        std::thread m_worker;
    };
}
