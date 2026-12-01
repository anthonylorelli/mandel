#include "BackgroundRenderer.h"
#include <utility>

namespace Mandelbrot
{
    BackgroundRenderer::BackgroundRenderer(NotifyReady notify, Compute compute, ExecutionMode executionMode, bool allowSoftwareGpu)
        : m_notify(std::move(notify))
        , m_compute(std::move(compute))
        , m_engine(executionMode, allowSoftwareGpu)
        , m_worker([this] { Run(); })
    {
    }

    BackgroundRenderer::~BackgroundRenderer()
    {
        Stop();
    }

    void BackgroundRenderer::DiscardCompletedLocked() noexcept
    {
        if (m_completed)
        {
            // A completed frame means the worker is idle and the back buffer is available.
            m_workBuffer = std::move(m_completed->iterations);
            m_workSamples = std::move(m_completed->samples);
            m_workPixels = std::move(m_completed->pixels);
            m_completed.reset();
        }
    }

    uint64_t BackgroundRenderer::Submit(
        const MandelbrotConfig& config,
        bool supersede,
        std::shared_ptr<const RenderColorRequest> color)
    {
        std::lock_guard lock(m_mutex);
        if (m_stopping) return 0;
        if (supersede)
        {
            ++m_generation;
            m_cancel.store(true, std::memory_order_relaxed);
            DiscardCompletedLocked();
        }
        const uint64_t id = ++m_nextId;
        m_pending = Request{ config, id, m_generation, std::move(color) };
        m_wake.notify_one();
        return id;
    }

    std::optional<RenderResult> BackgroundRenderer::TakeCompleted(std::vector<float>& displayedIterations,
        const std::function<bool(const RenderResult&)>& accept,
        std::vector<SubpixelSamples>* displayedSamples,
        std::vector<uint32_t>* displayedPixels)
    {
        std::lock_guard lock(m_mutex);
        if (!m_completed) return std::nullopt;
        if (!m_completed->result.error && accept && !accept(m_completed->result))
        {
            m_workBuffer.swap(m_completed->iterations);
            m_workSamples.swap(m_completed->samples);
            m_workPixels.swap(m_completed->pixels);
            m_completed.reset();
            m_wake.notify_one();
            return std::nullopt;
        }
        if (!m_completed->result.error)
        {
            displayedIterations.swap(m_completed->iterations);
            if (displayedSamples) displayedSamples->swap(m_completed->samples);
            if (displayedPixels && m_completed->result.hasColoredPixels)
            {
                displayedPixels->swap(m_completed->pixels);
            }
        }
        m_workBuffer.swap(m_completed->iterations);
        m_workSamples.swap(m_completed->samples);
        m_workPixels.swap(m_completed->pixels);
        auto result = std::move(m_completed->result);
        m_completed.reset();
        m_wake.notify_one();
        return result;
    }

    void BackgroundRenderer::SetReferenceAnchor(const BigFloat& targetX, const BigFloat& targetY)
    {
        std::lock_guard lock(m_mutex);
        m_hasAnchor = true;
        m_anchorX = targetX;
        m_anchorY = targetY;
        m_anchorDirty = true;
    }

    void BackgroundRenderer::ClearReferenceAnchor()
    {
        std::lock_guard lock(m_mutex);
        if (m_hasAnchor)
        {
            m_hasAnchor = false;
            m_anchorX.SetZero();
            m_anchorY.SetZero();
            m_anchorDirty = true;
        }
    }

    double BackgroundRenderer::ActiveRenderElapsedMs() const
    {
        std::lock_guard lock(m_mutex);
        if (!m_active) return 0.0;
        return std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - m_activeStart).count();
    }

    bool BackgroundRenderer::IsGpuAvailable() const noexcept
    {
        return m_gpuAvailable.load(std::memory_order_relaxed);
    }

    void BackgroundRenderer::Stop()
    {
        {
            std::lock_guard lock(m_mutex);
            m_stopping = true;
            m_cancel.store(true, std::memory_order_relaxed);
            m_pending.reset();
            m_completed.reset();
        }
        m_wake.notify_one();
        if (m_worker.joinable()) m_worker.join();
    }

    void BackgroundRenderer::Cancel()
    {
        std::lock_guard lock(m_mutex);
        ++m_generation;
        m_cancel.store(true, std::memory_order_relaxed);
        m_pending.reset();
        DiscardCompletedLocked();
    }

    void BackgroundRenderer::Run()
    {
        std::unique_lock lock(m_mutex);
        for (;;)
        {
            // Wait for presentation before reusing the back buffer. Neither frames nor UI
            // notifications accumulate when rendering or the UI is slower than the camera.
            m_wake.wait(lock, [this] { return m_stopping || (m_pending && !m_completed); });
            if (m_stopping) return;
            const Request request = std::move(*m_pending);
            m_pending.reset();
            m_cancel.store(false, std::memory_order_relaxed);
            m_active = true;
            m_activeStart = std::chrono::steady_clock::now();

            const bool syncAnchor = m_anchorDirty;
            const bool hasAnchor = m_hasAnchor;
            BigFloat anchorX;
            BigFloat anchorY;
            if (syncAnchor)
            {
                if (hasAnchor)
                {
                    anchorX = m_anchorX;
                    anchorY = m_anchorY;
                }
                m_anchorDirty = false;
            }
            lock.unlock();

            if (syncAnchor)
            {
                if (hasAnchor) m_engine.SetMovieReferenceHint(0.0, &anchorX, &anchorY);
                else m_engine.ClearMovieReferenceHint();
            }

            RenderResult result{};
            result.config = request.config;
            result.requestId = request.id;
            m_workSamples.clear();
            try
            {
                if (m_compute)
                {
                    result.elapsedMs = m_compute(request.config, m_workBuffer, &m_cancel);
                }
                else if (request.color)
                {
                    double fusedMs = 0.0;
                    if (m_engine.TryRenderInteractiveGpuFrame(
                            request.config,
                            request.color->theme,
                            request.color->frequency,
                            request.color->phaseOffset,
                            request.color->invert,
                            request.color->interiorColor,
                            &request.color->lighting,
                            request.color->histogramEqualize,
                            request.color->fastLiveSubpixels,
                            m_workPixels,
                            &m_workBuffer,
                            &m_cancel,
                            fusedMs))
                    {
                        result.elapsedMs = fusedMs;
                        result.colorElapsedMs = 0.0;
                        result.hasColoredPixels = !m_cancel.load(std::memory_order_relaxed);
                        result.paletteVersion = request.color->paletteVersion;
                    }
                    else
                    {
                        result.elapsedMs = m_engine.Compute(request.config, m_workBuffer, &m_cancel, &m_workSamples);
                        if (!m_cancel.load(std::memory_order_relaxed))
                        {
                            const auto colorStart = std::chrono::high_resolution_clock::now();
                            const size_t totalPixels =
                                static_cast<size_t>(request.config.width) * static_cast<size_t>(request.config.height);
                            if (totalPixels > 0 && m_workBuffer.size() >= totalPixels)
                            {
                                m_workPixels.resize(totalPixels);
                                request.color->theme.Recolor(
                                    m_workBuffer,
                                    m_workPixels.data(),
                                    totalPixels,
                                    request.color->frequency,
                                    request.color->phaseOffset,
                                    request.color->invert,
                                    request.color->interiorColor,
                                    request.config.fractalType,
                                    request.config.width,
                                    &m_workSamples,
                                    true,
                                    &request.color->lighting,
                                    request.color->histogramEqualize);
                                result.hasColoredPixels = true;
                                result.paletteVersion = request.color->paletteVersion;
                            }
                            result.colorElapsedMs = std::chrono::duration<double, std::milli>(
                                std::chrono::high_resolution_clock::now() - colorStart).count();
                        }
                    }
                }
                else
                {
                    result.elapsedMs = m_engine.Compute(request.config, m_workBuffer, &m_cancel, &m_workSamples);
                }
                if (!m_compute && m_engine.GetExecutionMode() == ExecutionMode::Gpu)
                {
                    m_gpuAvailable.store(m_engine.IsGpuAvailable(), std::memory_order_relaxed);
                }
            }
            catch (...)
            {
                result.error = std::current_exception();
            }

            lock.lock();
            m_active = false;
            if (m_stopping) return;
            if (m_cancel.load(std::memory_order_relaxed) || request.generation != m_generation || result.error)
            {
                const bool discard = !result.error || request.generation != m_generation;
                const double perturbThreshold = (m_engine.GetExecutionMode() == ExecutionMode::Gpu)
                    ? 16.0
                    : DeepZoomThreshold;
                if (!m_compute && (request.config.zoom >= perturbThreshold || result.error))
                {
                    // A canceled or failed deep render may have partially modified the reference cache.
                    lock.unlock();
                    m_engine.InvalidateDeepCache();
                    lock.lock();
                    if (m_stopping) return;
                }
                if (discard || request.generation != m_generation) continue;
            }
            m_completed = Completed{ std::move(result), std::move(m_workBuffer), std::move(m_workSamples), std::move(m_workPixels) };
            lock.unlock();
            try
            {
                if (m_notify) m_notify();
            }
            catch (...)
            {
                // A dispatcher may already have shut down. Never let a notification failure
                // escape a native worker thread; the owner can still stop and join it.
            }
            lock.lock();
        }
    }
}
