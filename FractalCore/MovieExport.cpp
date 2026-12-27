#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include "MovieExport.h"
#include "ExportPathUtils.h"
#include "MovieFrameRenderer.h"
#include "MovieZoomPyramid.h"
#include "GpuFractalSolver.h"
#include "MovieWriter.h"
#include "ViewStateJson.h"
#include <algorithm>
#include <condition_variable>
#include <exception>

#pragma comment(lib, "ole32.lib")

namespace Fractal
{
    namespace
    {
        struct Canceled {};

        void ThrowIfCanceled(const std::atomic<bool>& cancel)
        {
            if (cancel.load(std::memory_order_relaxed)) throw Canceled{};
        }

        struct ScopedThreadComMta
        {
            HRESULT status{ CoInitializeEx(nullptr, COINIT_MULTITHREADED) };
            ~ScopedThreadComMta() noexcept
            {
                if (SUCCEEDED(status)) CoUninitialize();
            }
        };

        // Single-slot bounded producer/consumer bridge between the fractal render thread
        // and the Media Foundation video encoder thread, propagating writer exceptions
        // back to the producer and aborting in-flight frame rendering immediately.
        class AsyncFrameEncoderQueue
        {
        public:
            AsyncFrameEncoderQueue(
                const MoviePlan& plan,
                uint32_t totalFrames,
                MovieWriter& writer,
                std::mutex& queueMutex,
                std::condition_variable& queueCv,
                std::atomic<bool>& cancel,
                std::atomic<bool>& renderAbort,
                std::atomic<uint32_t>& completed,
                std::atomic<float>& fraction,
                std::atomic<double>& currentZoom,
                std::mutex& previewMutex,
                std::optional<MoviePreview>& previewSlot)
                : m_plan(plan)
                , m_totalFrames(totalFrames)
                , m_writer(writer)
                , m_queueMutex(queueMutex)
                , m_queueCv(queueCv)
                , m_cancel(cancel)
                , m_renderAbort(renderAbort)
                , m_completed(completed)
                , m_fraction(fraction)
                , m_currentZoom(currentZoom)
                , m_previewMutex(previewMutex)
                , m_previewSlot(previewSlot)
            {
                m_thread = std::thread([this]() { EncoderLoop(); });
            }

            ~AsyncFrameEncoderQueue()
            {
                ShutdownAndJoin();
            }

            AsyncFrameEncoderQueue(const AsyncFrameEncoderQueue&) = delete;
            AsyncFrameEncoderQueue& operator=(const AsyncFrameEncoderQueue&) = delete;

            void CheckAbort()
            {
                {
                    std::lock_guard lock(m_queueMutex);
                    if (m_writerException) std::rethrow_exception(m_writerException);
                }
                ThrowIfCanceled(m_cancel);
            }

            void Enqueue(uint32_t frameIdx, std::vector<uint32_t>&& framePixels)
            {
                CheckAbort();
                {
                    std::unique_lock lock(m_queueMutex);
                    m_queueCv.wait(lock, [this]
                    {
                        return !m_pending.has_value() || m_encoderDone || m_writerException != nullptr ||
                               m_cancel.load(std::memory_order_acquire);
                    });
                    if (m_writerException) std::rethrow_exception(m_writerException);
                    ThrowIfCanceled(m_cancel);
                    if (m_encoderDone) throw Canceled{};
                    m_pending = PendingFrame{ frameIdx, std::move(framePixels) };
                    m_fraction.store(0.0f);
                }
                m_queueCv.notify_one();
            }

            void Finish()
            {
                ShutdownAndJoin();
                CheckAbort();
            }

        private:
            struct PendingFrame
            {
                uint32_t frame{};
                std::vector<uint32_t> pixels;
            };

            void ShutdownAndJoin() noexcept
            {
                {
                    std::lock_guard lock(m_queueMutex);
                    m_renderDone = true;
                }
                m_queueCv.notify_all();
                if (m_thread.joinable())
                {
                    m_thread.join();
                }
            }

            void EncoderLoop()
            {
                ScopedThreadComMta comMta;
                auto lastPreview = std::chrono::steady_clock::now();
                try
                {
                    for (;;)
                    {
                        PendingFrame item;
                        {
                            std::unique_lock lock(m_queueMutex);
                            m_queueCv.wait(lock, [this]
                            {
                                return m_pending.has_value() || m_renderDone ||
                                       m_cancel.load(std::memory_order_acquire);
                            });
                            if (m_cancel.load(std::memory_order_acquire)) break;
                            if (!m_pending.has_value())
                            {
                                if (m_renderDone) break;
                                continue;
                            }
                            item = std::move(*m_pending);
                            m_pending.reset();
                        }
                        m_queueCv.notify_one();

                        if (m_cancel.load(std::memory_order_acquire)) break;
                        m_writer.WriteFrame(item.pixels);
                        if (m_cancel.load(std::memory_order_acquire)) break;

                        m_currentZoom.store(m_plan.ZoomAt(static_cast<double>(item.frame)), std::memory_order_relaxed);
                        m_completed.store(item.frame + 1);

                        const auto now = std::chrono::steady_clock::now();
                        if (item.frame == 0 || item.frame + 1 == m_totalFrames ||
                            now - lastPreview >= std::chrono::seconds(15))
                        {
                            auto preview = MakeMoviePreview(item.pixels, m_plan.width, m_plan.height, item.frame + 1);
                            {
                                std::lock_guard lock(m_previewMutex);
                                m_previewSlot = std::move(preview);
                            }
                            lastPreview = now;
                        }
                    }
                }
                catch (...)
                {
                    std::lock_guard lock(m_queueMutex);
                    m_writerException = std::current_exception();
                    // Immediately abort in-flight frame rendering without marking user cancellation.
                    m_renderAbort.store(true, std::memory_order_release);
                }

                {
                    std::lock_guard lock(m_queueMutex);
                    m_pending.reset();
                    m_encoderDone = true;
                }
                m_queueCv.notify_all();
            }

            const MoviePlan& m_plan;
            uint32_t m_totalFrames{};
            MovieWriter& m_writer;
            std::mutex& m_queueMutex;
            std::condition_variable& m_queueCv;
            std::atomic<bool>& m_cancel;
            std::atomic<bool>& m_renderAbort;
            std::atomic<uint32_t>& m_completed;
            std::atomic<float>& m_fraction;
            std::atomic<double>& m_currentZoom;
            std::mutex& m_previewMutex;
            std::optional<MoviePreview>& m_previewSlot;

            std::optional<PendingFrame> m_pending;
            bool m_renderDone{ false };
            bool m_encoderDone{ false };
            std::exception_ptr m_writerException;
            std::thread m_thread;
        };

        void RenderZoomPyramidMovie(
            const MoviePlan& plan,
            ZoomPyramidPlan& pyramid,
            uint32_t totalFrames,
            int bandBudgetPixels,
            FractalEngine& engine,
            const std::atomic<bool>& renderAbort,
            std::atomic<float>& fraction,
            AsyncFrameEncoderQueue& queue)
        {
            const int kfBandRows = std::clamp(
                bandBudgetPixels / std::max(1, pyramid.keyframeWidth),
                64,
                pyramid.keyframeHeight);
            uint32_t nextFrameToEmit = 0;

            auto emitReadyFrames = [&](int maxReadyKf, auto&& lookupKfPixels)
            {
                while (nextFrameToEmit < totalFrames)
                {
                    const auto& assign = pyramid.frames[nextFrameToEmit];
                    const int maxNeeded = std::max(assign.primaryKeyframe, assign.secondaryKeyframe);
                    if (maxNeeded > maxReadyKf) break;

                    queue.CheckAbort();

                    const FractalConfig outCam = plan.CameraAt(static_cast<double>(nextFrameToEmit));
                    GpuMovieShutterParams shutter{};
                    const bool hasShutter = detail::BuildShutterParams(
                        plan, static_cast<double>(nextFrameToEmit), outCam, shutter);

                    const auto& primaryPixels = lookupKfPixels(assign.primaryKeyframe);
                    const auto& primaryKf = pyramid.keyframes[static_cast<size_t>(assign.primaryKeyframe)].camera;
                    const std::vector<uint32_t>* secondaryPixels = (assign.secondaryKeyframe >= 0)
                        ? &lookupKfPixels(assign.secondaryKeyframe)
                        : nullptr;
                    const FractalConfig* secondaryKf = (assign.secondaryKeyframe >= 0)
                        ? &pyramid.keyframes[static_cast<size_t>(assign.secondaryKeyframe)].camera
                        : nullptr;

                    std::vector<uint32_t> framePixels;
                    ResampleKeyframeFrame(
                        primaryPixels,
                        primaryKf,
                        secondaryPixels,
                        secondaryKf,
                        assign.blendWeight,
                        outCam,
                        hasShutter ? &shutter : nullptr,
                        framePixels,
                        renderAbort);
                    queue.CheckAbort();
                    queue.Enqueue(nextFrameToEmit, std::move(framePixels));
                    ++nextFrameToEmit;
                }
            };

            if (!pyramid.zoomIn)
            {
                // Zoom-out: keyframes are already ordered deepest -> shallowest, so every
                // subsequent keyframe directly reuses the previous keyframe's interior.
                // Equalize maxIterations within small chunks when autoScaleIterations is on
                // so stitched interiors and exteriors never have mismatched iteration limits.
                std::vector<uint32_t> prevKfPixels;
                std::vector<uint32_t> currKfPixels;
                const size_t numKf = pyramid.keyframes.size();
                for (size_t k = 0; k < numKf; ++k)
                {
                    queue.CheckAbort();

                    const bool reusePrevInner = ShouldSkipZoomOutInnerRect(k, plan.autoScaleIterations);
                    if (plan.autoScaleIterations && reusePrevInner)
                    {
                        pyramid.keyframes[k].camera.maxIterations =
                            pyramid.keyframes[k - 1].camera.maxIterations;
                    }

                    const auto& kfCam = pyramid.keyframes[k].camera;
                    KeyframeInnerRect innerRect{};
                    if (reusePrevInner)
                    {
                        innerRect = ComputeInnerSkipRect(kfCam, pyramid.keyframes[k - 1].camera);
                    }

                    currKfPixels = RenderMovieKeyframe(
                        plan,
                        kfCam,
                        innerRect.valid ? &innerRect : nullptr,
                        renderAbort,
                        [&fraction](float f) { fraction.store(std::clamp(f, 0.0f, 1.0f)); },
                        kfBandRows,
                        &engine);
                    queue.CheckAbort();

                    if (innerRect.valid)
                    {
                        CompositeInnerKeyframe(
                            currKfPixels,
                            kfCam,
                            prevKfPixels,
                            pyramid.keyframes[k - 1].camera,
                            innerRect,
                            renderAbort);
                        queue.CheckAbort();
                    }

                    const int kInt = static_cast<int>(k);
                    emitReadyFrames(kInt, [&](int idx) -> const std::vector<uint32_t>&
                    {
                        return (idx == kInt) ? currKfPixels : prevKfPixels;
                    });

                    prevKfPixels = std::move(currKfPixels);
                }
                return;
            }

            // Zoom-in: process small reverse chunks within RAM budget so each coarser
            // keyframe reuses the deeper keyframe's interior, then stream frames forward.
            const size_t maxChunk = ComputeZoomPyramidChunkSize(pyramid.keyframeWidth, pyramid.keyframeHeight);
            const size_t numKf = pyramid.keyframes.size();
            int carryOverIdx = -1;
            std::vector<uint32_t> carryOverPixels;

            for (size_t chunkStart = 0; chunkStart < numKf;)
            {
                const size_t chunkEnd = ComputeZoomPyramidChunkEnd(chunkStart, numKf, maxChunk);
                const size_t chunkCount = chunkEnd - chunkStart;

                if (plan.autoScaleIterations && chunkCount > 1)
                {
                    const int chunkMaxIter = pyramid.keyframes[chunkEnd - 1].camera.maxIterations;
                    for (size_t k = chunkStart; k < chunkEnd; ++k)
                    {
                        pyramid.keyframes[k].camera.maxIterations = chunkMaxIter;
                    }
                }

                std::vector<std::vector<uint32_t>> chunkPixels(chunkCount);
                for (size_t step = 0; step < chunkCount; ++step)
                {
                    const size_t k = chunkEnd - 1 - step;
                    queue.CheckAbort();

                    const auto& kfCam = pyramid.keyframes[k].camera;
                    KeyframeInnerRect innerRect{};
                    if (k + 1 < chunkEnd)
                    {
                        innerRect = ComputeInnerSkipRect(kfCam, pyramid.keyframes[k + 1].camera);
                    }

                    auto rendered = RenderMovieKeyframe(
                        plan,
                        kfCam,
                        innerRect.valid ? &innerRect : nullptr,
                        renderAbort,
                        [&fraction, step, chunkCount](float f)
                        {
                            const float combined =
                                (static_cast<float>(step) + std::clamp(f, 0.0f, 1.0f)) / static_cast<float>(chunkCount);
                            fraction.store(std::clamp(combined, 0.0f, 1.0f));
                        },
                        kfBandRows,
                        &engine);
                    queue.CheckAbort();

                    if (innerRect.valid)
                    {
                        CompositeInnerKeyframe(
                            rendered,
                            kfCam,
                            chunkPixels[k + 1 - chunkStart],
                            pyramid.keyframes[k + 1].camera,
                            innerRect,
                            renderAbort);
                        queue.CheckAbort();
                    }
                    chunkPixels[k - chunkStart] = std::move(rendered);
                }

                emitReadyFrames(static_cast<int>(chunkEnd - 1), [&](int idx) -> const std::vector<uint32_t>&
                {
                    if (idx == carryOverIdx) return carryOverPixels;
                    return chunkPixels[static_cast<size_t>(idx) - chunkStart];
                });

                carryOverPixels.clear();
                carryOverPixels.shrink_to_fit();
                carryOverIdx = -1;

                if (nextFrameToEmit < totalFrames &&
                    pyramid.frames[nextFrameToEmit].primaryKeyframe == static_cast<int>(chunkEnd - 1))
                {
                    carryOverIdx = static_cast<int>(chunkEnd - 1);
                    carryOverPixels = std::move(chunkPixels.back());
                }

                chunkStart = chunkEnd;
            }
        }
    }

    MovieExporter::MovieExporter(MoviePlan plan, std::wstring destination)
        : m_currentZoom(plan.start.zoom)
        , m_total(plan.FrameCount())
        , m_startTime(std::chrono::steady_clock::now())
    {
        if (destination.empty())
            throw std::invalid_argument("Movie export destination path is empty.");
        plan.ValidateForEncoding();
        m_planning.store(plan.autoRetarget || plan.HasAudioTrack());
        m_worker = std::thread([this, plan = std::move(plan), destination = std::move(destination)]() mutable
        { Run(std::move(plan), std::move(destination)); });
    }

    MovieExporter::~MovieExporter() { Stop(); }

    void MovieExporter::Cancel()
    {
        {
            std::lock_guard lock(m_queueMutex);
            m_cancel.store(true, std::memory_order_release);
            m_renderAbort.store(true, std::memory_order_release);
        }
        m_queueCv.notify_all();
    }

    void MovieExporter::Stop() { Cancel(); if (m_worker.joinable()) m_worker.join(); }

    MovieProgress MovieExporter::Progress() const
    {
        std::lock_guard lock(m_mutex);
        const auto end = m_finished ? m_endTime : std::chrono::steady_clock::now();
        const double elapsed = std::max(0.0, std::chrono::duration<double>(end - m_startTime).count());
        return {
            m_completed.load(),
            m_total,
            m_fraction.load(),
            m_finished,
            m_canceled,
            m_planning.load(),
            m_error,
            elapsed,
            m_currentZoom.load(std::memory_order_relaxed)
        };
    }

    std::optional<MoviePreview> MovieExporter::TakePreview()
    {
        std::lock_guard lock(m_mutex);
        auto result = std::move(m_preview);
        m_preview.reset();
        return result;
    }

    void MovieExporter::Run(MoviePlan plan, std::wstring destination)
    {
        try
        {
            m_planning.store(plan.autoRetarget || plan.HasAudioTrack());
            DecodedAudioTrack decodedAudio{};
            if (!plan.PrepareAudioTimeline(m_cancel, plan.audioMuxEnabled ? &decodedAudio : nullptr))
                throw Canceled{};

            EncodedAacTrack encodedAudio{};
            if (plan.HasAudioTrack() && plan.audioMuxEnabled && !decodedAudio.Empty())
            {
                encodedAudio = EncodeStereoPcmToAac(decodedAudio, 192000u, &m_cancel);
                ThrowIfCanceled(m_cancel);
            }
            decodedAudio.interleavedPcm.clear();
            decodedAudio.interleavedPcm.shrink_to_fit();

            if (!plan.PrepareAutoTargets(m_cancel)) throw Canceled{};
            m_planning.store(false);

            detail::ScopedStagingFile staging(destination, "Cannot create movie output");
            {
                MovieWriter writer(staging.StagingPath(), plan.width, plan.height, plan.fps, plan.codec, &m_renderAbort);
                if (!encodedAudio.Empty())
                {
                    writer.SetAudioTrack(encodedAudio);
                }
                FractalEngine engine(plan.useGpu ? ExecutionMode::Gpu : ExecutionMode::Automatic);
                const double peakZoom = std::max(plan.start.zoom, plan.endZoom);
                if (!plan.start.juliaSet)
                {
                    if (!plan.autoRetarget)
                    {
                        const bool zoomIn = (plan.endZoom >= plan.start.zoom);
                        engine.SetMovieReferenceHint(
                            peakZoom,
                            zoomIn ? &plan.targetX : &plan.start.hpCenterX,
                            zoomIn ? &plan.targetY : &plan.start.hpCenterY);
                    }
                    else
                    {
                        engine.SetMovieReferenceHint(peakZoom);
                    }
                }

                AsyncFrameEncoderQueue queue(
                    plan,
                    m_total,
                    writer,
                    m_queueMutex,
                    m_queueCv,
                    m_cancel,
                    m_renderAbort,
                    m_completed,
                    m_fraction,
                    m_currentZoom,
                    m_mutex,
                    m_preview);

                const int bandBudgetPixels = (plan.useGpu && engine.IsGpuAvailable()) ? (3840 * 1080) : (1920 * 270);
                const int exportBandRows = std::clamp(bandBudgetPixels / std::max(1, plan.width), 64, plan.height);

                ZoomPyramidPlan pyramid = PlanZoomKeyframes(plan);
                if (pyramid.enabled)
                {
                    RenderZoomPyramidMovie(
                        plan, pyramid, m_total, bandBudgetPixels, engine, m_renderAbort, m_fraction, queue);
                }
                else
                {
                    for (uint32_t frame = 0; frame < m_total; ++frame)
                    {
                        queue.CheckAbort();
                        auto pixels = RenderMovieFrame(
                            plan,
                            frame,
                            m_renderAbort,
                            [this](float fraction) { m_fraction.store(fraction); },
                            exportBandRows,
                            &engine);
                        queue.Enqueue(frame, std::move(pixels));
                    }
                }

                queue.Finish();
                writer.Finish();
            }

            ThrowIfCanceled(m_cancel);
            staging.Commit("Cannot save completed movie");
        }
        catch (const Canceled&)
        {
            std::lock_guard lock(m_mutex);
            m_canceled = true;
        }
        catch (const std::exception& error)
        {
            std::lock_guard lock(m_mutex);
            m_error = detail::ExceptionMessageToWide(error, L"Unexpected movie export error.");
        }
        catch (...)
        {
            std::lock_guard lock(m_mutex);
            m_error = L"Unexpected movie export error.";
        }

        m_planning.store(false);
        std::lock_guard lock(m_mutex);
        m_endTime = std::chrono::steady_clock::now();
        m_finished = true;
    }
}
