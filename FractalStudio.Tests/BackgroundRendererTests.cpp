#include "pch.h"
#include "TestHarness.h"
#include "BackgroundRenderer.h"
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <thread>

using namespace Fractal;
using namespace std::chrono_literals;

namespace
{
    double FilteredPixelError(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b, int width, int height)
    {
        double squared = 0.0;
        for (int y = 1; y < height - 1; ++y)
        {
            for (int x = 1; x < width - 1; ++x)
            {
                for (int shift : { 0, 8, 16 })
                {
                    double delta = 0.0;
                    for (int dy = -1; dy <= 1; ++dy)
                    {
                        for (int dx = -1; dx <= 1; ++dx)
                        {
                            const size_t i = static_cast<size_t>(y + dy) * static_cast<size_t>(width) +
                                static_cast<size_t>(x + dx);
                            delta += static_cast<int>((a[i] >> shift) & 255) - static_cast<int>((b[i] >> shift) & 255);
                        }
                    }
                    squared += (delta * delta) / 81.0;
                }
            }
        }
        return std::sqrt(squared / ((width - 2.0) * (height - 2.0) * 3.0));
    }

    struct Notifications
    {
        std::mutex mutex;
        std::condition_variable changed;
        size_t count{};
        void Ready()
        {
            std::lock_guard lock(mutex);
            ++count;
            changed.notify_all();
        }
        bool Wait(size_t expected, std::chrono::seconds timeout = 5s)
        {
            std::unique_lock lock(mutex);
            return changed.wait_for(lock, timeout, [&] { return count >= expected; });
        }
    };

    // The first computation stays in flight until released or canceled. Tests can replace
    // pending requests deterministically without depending on fractal render timings.
    struct ControlledCompute
    {
        std::mutex mutex;
        std::condition_variable changed;
        bool released{};
        bool canceled{};
        std::vector<double> zooms;
        std::thread::id threadId;

        double Run(const FractalConfig& config, std::vector<float>& out, const std::atomic<bool>* cancel)
        {
            std::unique_lock lock(mutex);
            threadId = std::this_thread::get_id();
            zooms.push_back(config.zoom);
            changed.notify_all();
            if (zooms.size() == 1)
            {
                while (!released && !cancel->load()) changed.wait_for(lock, 1ms);
                canceled = cancel->load();
            }
            out.assign(static_cast<size_t>(config.width) * config.height, static_cast<float>(config.zoom));
            return config.zoom;
        }
        bool WaitStarted()
        {
            std::unique_lock lock(mutex);
            return changed.wait_for(lock, 5s, [&] { return !zooms.empty(); });
        }
        void Release()
        {
            std::lock_guard lock(mutex);
            released = true;
            changed.notify_all();
        }
    };
}

TEST_CASE(BackgroundRenderer, CalculatesOffThreadAndKeepsOnlyLatestPendingView)
{
    Notifications notifications;
    ControlledCompute compute;
    BackgroundRenderer renderer([&] { notifications.Ready(); },
        [&](const auto& config, auto& out, auto cancel) { return compute.Run(config, out, cancel); });
    FractalConfig config;
    config.width = 16;
    config.height = 12;
    const auto firstId = renderer.Submit(config);
    ASSERT_TRUE(compute.WaitStarted());
    uint64_t lastId{};
    for (int i = 2; i <= 25; ++i)
    {
        config.zoom = i;
        lastId = renderer.Submit(config, false);
    }
    config.zoom = 999; // Requests own their snapshots.
    compute.Release();
    ASSERT_TRUE(notifications.Wait(1));
    std::vector<float> pixels;
    auto first = renderer.TakeCompleted(pixels);
    ASSERT_TRUE(first.has_value());
    ASSERT_EQ(firstId, first->requestId);
    ASSERT_EQ(1.0f, pixels.front());
    ASSERT_TRUE(notifications.Wait(2));
    auto last = renderer.TakeCompleted(pixels);
    ASSERT_TRUE(last.has_value());
    ASSERT_EQ(lastId, last->requestId);
    ASSERT_EQ(25.0, last->config.zoom);
    ASSERT_EQ(25.0f, pixels.front());
    renderer.Stop();
    ASSERT_EQ(static_cast<size_t>(2), compute.zooms.size());
    ASSERT_FALSE(compute.canceled);
    ASSERT_TRUE(compute.threadId != std::this_thread::get_id());
}

TEST_CASE(BackgroundRenderer, ViewChangeCancelsActiveWorkAndRejectsStaleFrame)
{
    Notifications notifications;
    ControlledCompute compute;
    BackgroundRenderer renderer([&] { notifications.Ready(); },
        [&](const auto& config, auto& out, auto cancel) { return compute.Run(config, out, cancel); });
    FractalConfig config;
    renderer.Submit(config);
    ASSERT_TRUE(compute.WaitStarted());
    config.fractalType = FractalType::Newton;
    config.width = 31;
    config.height = 23;
    config.zoom = 2.0;
    const auto id = renderer.Submit(config);
    ASSERT_TRUE(notifications.Wait(1));
    std::vector<float> pixels;
    auto result = renderer.TakeCompleted(pixels);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(id, result->requestId);
    ASSERT_EQ(static_cast<int>(FractalType::Newton), static_cast<int>(result->config.fractalType));
    ASSERT_EQ(31, result->config.width);
    ASSERT_EQ(23, result->config.height);
    ASSERT_EQ(static_cast<size_t>(31 * 23), pixels.size());
    ASSERT_EQ(2.0f, pixels.front());
    renderer.Stop();
    ASSERT_TRUE(compute.canceled);
    ASSERT_EQ(static_cast<size_t>(1), notifications.count);
}

TEST_CASE(BackgroundRenderer, UnpublishedFrameIsInvalidatedByNewView)
{
    Notifications notifications;
    BackgroundRenderer renderer([&] { notifications.Ready(); },
        [](const auto& config, auto& out, auto) { out.assign(1, static_cast<float>(config.zoom)); return 1.0; });
    FractalConfig config;
    renderer.Submit(config);
    ASSERT_TRUE(notifications.Wait(1));
    config.zoom = 2.0;
    auto id = renderer.Submit(config);
    ASSERT_TRUE(notifications.Wait(2));
    std::vector<float> pixels;
    auto result = renderer.TakeCompleted(pixels);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(id, result->requestId);
    ASSERT_EQ(2.0f, pixels.front());
}

TEST_CASE(BackgroundRenderer, StopCancelsActiveWorkAndDropsPendingRequests)
{
    Notifications notifications;
    ControlledCompute compute;
    BackgroundRenderer renderer([&] { notifications.Ready(); },
        [&](const auto& config, auto& out, auto cancel) { return compute.Run(config, out, cancel); });
    FractalConfig config;
    renderer.Submit(config);
    ASSERT_TRUE(compute.WaitStarted());
    config.zoom = 2.0;
    renderer.Submit(config, false);
    renderer.Stop();
    renderer.Stop();
    ASSERT_TRUE(compute.canceled);
    ASSERT_EQ(static_cast<size_t>(1), compute.zooms.size());
    ASSERT_EQ(static_cast<size_t>(0), notifications.count);
    ASSERT_EQ(uint64_t{ 0 }, renderer.Submit(config));
    std::vector<float> pixels{ 42.0f };
    ASSERT_FALSE(renderer.TakeCompleted(pixels).has_value());
    ASSERT_EQ(42.0f, pixels.front());
}

TEST_CASE(BackgroundRenderer, CancelWithoutReplacementKeepsDisplayedPixels)
{
    Notifications notifications;
    std::mutex mu;
    std::condition_variable cv;
    int callCount = 0;
    bool secondStarted = false;
    bool secondFinished = false;
    bool secondCanceled = false;

    BackgroundRenderer renderer([&] { notifications.Ready(); },
        [&](const auto& config, auto& out, const std::atomic<bool>* cancel)
        {
            int thisCall = 0;
            {
                std::lock_guard lock(mu);
                thisCall = ++callCount;
                if (thisCall == 2)
                {
                    secondStarted = true;
                    cv.notify_all();
                }
            }
            if (thisCall == 2)
            {
                std::unique_lock lock(mu);
                while (!cancel->load()) cv.wait_for(lock, 1ms);
                secondCanceled = cancel->load();
                out.assign(static_cast<size_t>(config.width) * config.height, 999.0f);
                secondFinished = true;
                cv.notify_all();
                return 0.0;
            }
            out.assign(static_cast<size_t>(config.width) * config.height, static_cast<float>(config.zoom));
            return config.zoom;
        });

    // 1. Render and display initial frame (zoom = 1.0)
    FractalConfig config;
    config.width = 4;
    config.height = 4;
    config.zoom = 1.0;
    renderer.Submit(config);
    ASSERT_TRUE(notifications.Wait(1));
    std::vector<float> displayed;
    auto first = renderer.TakeCompleted(displayed);
    ASSERT_TRUE(first.has_value());
    ASSERT_EQ(static_cast<size_t>(16), displayed.size());
    ASSERT_EQ(1.0f, displayed.front());

    // 2. Submit a second frame, wait until worker is actively running it, then Cancel() WITHOUT replacement.
    config.zoom = 2.0;
    renderer.Submit(config);
    {
        std::unique_lock lock(mu);
        ASSERT_TRUE(cv.wait_for(lock, 5s, [&] { return secondStarted; }));
    }
    renderer.Cancel();
    {
        std::unique_lock lock(mu);
        ASSERT_TRUE(cv.wait_for(lock, 5s, [&] { return secondFinished; }));
        ASSERT_TRUE(secondCanceled);
    }

    // Worker must NOT publish the canceled frame and displayed pixels must remain intact.
    std::this_thread::sleep_for(10ms);
    ASSERT_EQ(static_cast<size_t>(1), notifications.count);
    ASSERT_FALSE(renderer.TakeCompleted(displayed).has_value());
    ASSERT_EQ(static_cast<size_t>(16), displayed.size());
    ASSERT_EQ(1.0f, displayed.front());

    // 3. Subsequent render after standalone Cancel() still succeeds normally.
    config.zoom = 3.0;
    renderer.Submit(config);
    ASSERT_TRUE(notifications.Wait(2));
    auto third = renderer.TakeCompleted(displayed);
    ASSERT_TRUE(third.has_value());
    ASSERT_EQ(3.0, third->config.zoom);
    ASSERT_EQ(3.0f, displayed.front());
    renderer.Stop();
}

TEST_CASE(BackgroundRenderer, ErrorsPreserveDisplayedPixelsAndWorkerCanRecover)
{
    Notifications notifications;
    BackgroundRenderer renderer([&] { notifications.Ready(); },
        [](const auto& config, auto& out, auto)
        {
            out.assign(4, -99.0f);
            if (config.zoom == 1.0) throw std::runtime_error("test render failure");
            out.assign(4, 2.0f);
            return 3.0;
        });
    FractalConfig config;
    std::vector<float> pixels{ 42.0f };
    renderer.Submit(config);
    ASSERT_TRUE(notifications.Wait(1));
    std::vector<SubpixelSamples> samples{ {0, 1.0f, {42.0f,42.0f,42.0f,42.0f}} };
    auto failed = renderer.TakeCompleted(pixels, {}, &samples);
    ASSERT_TRUE(failed.has_value());
    ASSERT_TRUE(failed->error != nullptr);
    ASSERT_EQ(static_cast<size_t>(1), pixels.size());
    ASSERT_EQ(42.0f, pixels.front());
    ASSERT_EQ(static_cast<size_t>(1), samples.size());
    ASSERT_EQ(42.0f, samples.front().iterations[0]);
    config.zoom = 2.0;
    renderer.Submit(config);
    ASSERT_TRUE(notifications.Wait(2));
    auto recovered = renderer.TakeCompleted(pixels, {}, &samples);
    ASSERT_TRUE(recovered.has_value());
    ASSERT_FALSE(recovered->error != nullptr);
    ASSERT_EQ(3.0, recovered->elapsedMs);
    ASSERT_EQ(2.0f, pixels.front());
    ASSERT_TRUE(samples.empty());
}

TEST_CASE(BackgroundRenderer, ExchangesTwoReusableBuffers)
{
    Notifications notifications;
    std::vector<const float*> buffers;
    BackgroundRenderer renderer([&] { notifications.Ready(); },
        [&](const auto&, auto& out, auto)
        {
            out.assign(64, 7.0f);
            buffers.push_back(out.data());
            return 1.0;
        });
    std::vector<float> pixels(64);
    const float* initial = pixels.data();
    FractalConfig config;
    for (size_t i = 0; i < 4; ++i)
    {
        renderer.Submit(config);
        ASSERT_TRUE(notifications.Wait(i + 1));
        ASSERT_TRUE(renderer.TakeCompleted(pixels).has_value());
        ASSERT_EQ(7.0f, pixels.front());
    }
    renderer.Stop();
    ASSERT_TRUE(buffers[0] != initial);
    ASSERT_TRUE(buffers[1] == initial);
    ASSERT_TRUE(buffers[0] == buffers[2]);
    ASSERT_TRUE(buffers[1] == buffers[3]);
}

TEST_CASE(BackgroundRenderer, RejectedPresentationKeepsTheDisplayedBuffer)
{
    Notifications notifications;
    BackgroundRenderer renderer([&] { notifications.Ready(); },
        [](const auto& config, auto& out, auto) { out.assign(4, static_cast<float>(config.zoom)); return 1.0; });
    FractalConfig config;
    std::vector<float> pixels{ 42.0f };
    std::vector<SubpixelSamples> samples{ {0, 1.0f, {42.0f,42.0f,42.0f,42.0f}} };
    renderer.Submit(config);
    ASSERT_TRUE(notifications.Wait(1));
    ASSERT_FALSE(renderer.TakeCompleted(pixels, [](const RenderResult&) { return false; }, &samples).has_value());
    ASSERT_EQ(static_cast<size_t>(1), pixels.size());
    ASSERT_EQ(42.0f, pixels.front());
    ASSERT_EQ(static_cast<size_t>(1), samples.size());
    ASSERT_EQ(42.0f, samples.front().iterations[0]);
    config.zoom = 2.0;
    renderer.Submit(config, false);
    ASSERT_TRUE(notifications.Wait(2));
    ASSERT_TRUE(renderer.TakeCompleted(pixels, {}, &samples).has_value());
    ASSERT_EQ(2.0f, pixels.front());
    ASSERT_TRUE(samples.empty());
}

TEST_CASE(BackgroundRenderer, PixelValuesMatchSynchronousEngineForEveryFractal)
{
    Notifications notifications;
    BackgroundRenderer renderer([&] { notifications.Ready(); });
    FractalEngine synchronous;
    size_t requestCount = 0;
    std::vector<float> displayed;
    std::vector<SubpixelSamples> displayedSamples;
    for (auto type : GetAllFractalTypes())
        for (bool deep : { false, true })
        {
            FractalConfig config;
            config.fractalType = type;
            config.width = 33;
            config.height = 25;
            config.maxIterations = 800;
            if (deep)
            {
                config.SetCenter(type == FractalType::Newton ? BigFloat() : BigFloat(-2.0) + BigFloat(1e-25), BigFloat(1e-25));
                config.zoom = 1e25;
            }
            for (int stride : { 1, 3 })
            {
                config.renderStride = stride;
                renderer.Submit(config);
                ASSERT_TRUE(notifications.Wait(++requestCount));
                auto result = renderer.TakeCompleted(displayed, {}, &displayedSamples);
                ASSERT_TRUE(result.has_value());
                ASSERT_FALSE(result->error != nullptr);
                std::vector<float> expected;
                std::vector<SubpixelSamples> expectedSamples;
                synchronous.Compute(config, expected, nullptr, &expectedSamples);
                ASSERT_TRUE(expected == displayed);
                ASSERT_EQ(expectedSamples.size(), displayedSamples.size());
                for (size_t i = 0; i < expectedSamples.size(); ++i)
                {
                    ASSERT_EQ(expectedSamples[i].pixelIndex, displayedSamples[i].pixelIndex);
                    ASSERT_EQ(expectedSamples[i].weight, displayedSamples[i].weight);
                    ASSERT_TRUE(expectedSamples[i].iterations == displayedSamples[i].iterations);
                }
            }
        }
}

TEST_CASE(BackgroundRenderer, GpuExecutionModeRendersAndCancelsCleanly)
{
    Notifications notifications;
    BackgroundRenderer renderer([&] { notifications.Ready(); }, {}, ExecutionMode::Gpu, true);

    std::vector<float> displayed;
    std::vector<SubpixelSamples> displayedSamples;

    // 1. Shallow animated frame (renderStride = 2) renders cleanly and matches CPU output
    FractalConfig animCfg;
    animCfg.width = 48;
    animCfg.height = 36;
    animCfg.maxIterations = 256;
    animCfg.renderStride = 2;
    animCfg.edgeRefine = true;
    renderer.Submit(animCfg);
    ASSERT_TRUE(notifications.Wait(1, 30s));
    auto res1 = renderer.TakeCompleted(displayed, {}, &displayedSamples);
    ASSERT_TRUE(res1.has_value());
    ASSERT_FALSE(res1->error != nullptr);
    ASSERT_TRUE(renderer.IsGpuAvailable());
    const size_t total1 = static_cast<size_t>(animCfg.width) * static_cast<size_t>(animCfg.height);
    ASSERT_EQ(total1, displayed.size());

    // GPU evaluates renderStride > 1 at full resolution, so compare against CPU renderStride = 1.
    FractalConfig fullCpuCfg = animCfg;
    fullCpuCfg.renderStride = 1;
    FractalEngine cpuEngine(ExecutionMode::Automatic);
    std::vector<float> cpuAnim;
    cpuEngine.Compute(fullCpuCfg, cpuAnim);
    ASSERT_EQ(total1, cpuAnim.size());
    size_t matchedAnim = 0;
    for (size_t i = 0; i < total1; ++i)
    {
        ASSERT_TRUE(std::isfinite(displayed[i]));
        if ((displayed[i] < 0.0f && cpuAnim[i] < 0.0f) ||
            (displayed[i] >= 0.0f && cpuAnim[i] >= 0.0f && std::abs(displayed[i] - cpuAnim[i]) < 0.1f))
        {
            ++matchedAnim;
        }
    }
    ASSERT_GT(matchedAnim, total1 * 98 / 100);

    // 2. Deep perturbation frame (zoom > GpuPerturbationThreshold) at Misiurewicz point c = i
    //    renders rich escaping structure matching CPU deep perturbation, and can be canceled/stopped
    FractalConfig deepCfg;
    deepCfg.width = 40;
    deepCfg.height = 30;
    deepCfg.SetCenter(BigFloat(0.0), BigFloat(1.0));
    deepCfg.zoom = 1e18;
    deepCfg.maxIterations = 1200;
    renderer.Submit(deepCfg);
    ASSERT_TRUE(notifications.Wait(2, 30s));
    auto res2 = renderer.TakeCompleted(displayed, {}, &displayedSamples);
    ASSERT_TRUE(res2.has_value());
    ASSERT_FALSE(res2->error != nullptr);
    const size_t total2 = static_cast<size_t>(deepCfg.width) * static_cast<size_t>(deepCfg.height);
    ASSERT_EQ(total2, displayed.size());

    std::vector<float> cpuDeep;
    cpuEngine.Compute(deepCfg, cpuDeep);
    ASSERT_EQ(total2, cpuDeep.size());
    float minDeep = 1e30f;
    float maxDeep = -1e30f;
    size_t escapedDeep = 0;
    size_t matchedDeep = 0;
    for (size_t i = 0; i < total2; ++i)
    {
        const float v = displayed[i];
        ASSERT_TRUE(std::isfinite(v));
        if (v >= 0.0f)
        {
            ++escapedDeep;
            minDeep = std::min(minDeep, v);
            maxDeep = std::max(maxDeep, v);
        }
        if ((v < 0.0f && cpuDeep[i] < 0.0f) ||
            (v >= 0.0f && cpuDeep[i] >= 0.0f && std::abs(v - cpuDeep[i]) < 0.1f))
        {
            ++matchedDeep;
        }
    }
    ASSERT_GT(escapedDeep, total2 / 4);
    ASSERT_GT(maxDeep - minDeep, 5.0f);
    ASSERT_GT(matchedDeep, total2 * 98 / 100);

    // Rapid replacement + stop verifies clean cancellation and deep-cache invalidation
    deepCfg.zoom = 2e18;
    renderer.Submit(deepCfg);
    renderer.Cancel();
    renderer.Stop();
}

TEST_CASE(BackgroundRenderer, PreColoredLiveFramesDeliverPixelsOffThreadForGpuAndCpuFallback)
{
    Notifications notifications;
    BackgroundRenderer renderer([&] { notifications.Ready(); }, {}, ExecutionMode::Gpu, true);

    auto colorReq = std::make_shared<RenderColorRequest>();
    colorReq->palette.theme.SetPreset(PresetTheme::Inferno);
    colorReq->palette.frequency = 1.25f;
    colorReq->palette.phaseOffset = 0.15f;
    colorReq->palette.invert = false;
    colorReq->palette.interiorColor = 0xFF000000;
    colorReq->fastLiveSubpixels = true;
    colorReq->paletteVersion = 42;

    // 1. GPU-accelerated Mandelbrot live zoom frame (fused GPU coloring path + anchor hint)
    FractalConfig gpuCfg;
    gpuCfg.width = 64;
    gpuCfg.height = 48;
    gpuCfg.SetCenter(
        BigFloat("-0.743643887037158704752191506114774"),
        BigFloat("0.131825904205311970493132056385139"));
    gpuCfg.zoom = 200.0;
    gpuCfg.maxIterations = 400;
    gpuCfg.renderStride = 2;
    gpuCfg.edgeRefine = true;

    renderer.SetReferenceAnchor(gpuCfg.hpCenterX, gpuCfg.hpCenterY);
    renderer.Submit(gpuCfg, true, colorReq);
    ASSERT_TRUE(notifications.Wait(1, 30s));

    std::vector<float> displayedIters;
    std::vector<SubpixelSamples> displayedSamples;
    std::vector<uint32_t> displayedPixels;
    auto gpuRes = renderer.TakeCompleted(displayedIters, {}, &displayedSamples, &displayedPixels);
    ASSERT_TRUE(gpuRes.has_value());
    ASSERT_FALSE(gpuRes->error != nullptr);
    ASSERT_TRUE(renderer.IsGpuAvailable());
    ASSERT_TRUE(gpuRes->hasColoredPixels);
    ASSERT_EQ(uint64_t{ 42 }, gpuRes->paletteVersion);
    const size_t gpuCount = static_cast<size_t>(gpuCfg.width) * gpuCfg.height;
    ASSERT_EQ(gpuCount, displayedIters.size());
    ASSERT_EQ(gpuCount, displayedPixels.size());

    // Verify off-thread GPU pre-coloring matches synchronous TryRenderInteractiveGpuFrame bit-for-bit,
    // and closely matches full-resolution supersampled CPU Inferno rendering.
    FractalEngine syncGpu(ExecutionMode::Gpu, true);
    syncGpu.SetMovieReferenceHint(0.0, &gpuCfg.hpCenterX, &gpuCfg.hpCenterY);
    std::vector<uint32_t> syncGpuPixels;
    std::vector<float> syncGpuIters;
    double syncGpuMs = 0.0;
    ASSERT_TRUE(syncGpu.TryRenderInteractiveGpuFrame(
        gpuCfg,
        colorReq->palette.theme,
        colorReq->palette.frequency,
        colorReq->palette.phaseOffset,
        colorReq->palette.invert,
        colorReq->palette.interiorColor,
        &colorReq->palette.lighting,
        colorReq->palette.histogramEqualize,
        colorReq->fastLiveSubpixels,
        syncGpuPixels,
        &syncGpuIters,
        nullptr,
        syncGpuMs));
    ASSERT_TRUE(syncGpuIters == displayedIters);
    ASSERT_TRUE(syncGpuPixels == displayedPixels);

    FractalConfig fullCpuCfg = gpuCfg;
    fullCpuCfg.renderStride = 1;
    FractalEngine cpuEngine(ExecutionMode::Automatic);
    std::vector<float> cpuIters;
    std::vector<SubpixelSamples> cpuSubs;
    cpuEngine.Compute(fullCpuCfg, cpuIters, nullptr, &cpuSubs);
    std::vector<uint32_t> expectedGpuPixels(gpuCount);
    colorReq->palette.theme.Recolor(
        cpuIters, expectedGpuPixels.data(), gpuCount,
        colorReq->palette,
        RecolorContext{ fullCpuCfg.fractalType, fullCpuCfg.width, &cpuSubs, true });

    const uint32_t firstPixel = displayedPixels.front();
    bool hasDistinctColor = false;
    for (uint32_t px : displayedPixels)
    {
        ASSERT_EQ(uint32_t{ 0xFF000000u }, px & 0xFF000000u);
        if (px != firstPixel) hasDistinctColor = true;
    }
    ASSERT_TRUE(hasDistinctColor);
    ASSERT_LT(FilteredPixelError(expectedGpuPixels, displayedPixels, gpuCfg.width, gpuCfg.height), 6.0);

    // 2. CPU-fallback fractal (Newton at zoom >= 16) still pre-colors off the UI thread
    FractalConfig cpuFallbackCfg;
    cpuFallbackCfg.fractalType = FractalType::Newton;
    cpuFallbackCfg.width = 48;
    cpuFallbackCfg.height = 36;
    cpuFallbackCfg.SetCenter(0.0, 0.0);
    cpuFallbackCfg.zoom = 32.0;
    cpuFallbackCfg.maxIterations = 120;
    cpuFallbackCfg.renderStride = 2;
    cpuFallbackCfg.edgeRefine = true;

    renderer.ClearReferenceAnchor();
    renderer.Submit(cpuFallbackCfg, true, colorReq);
    ASSERT_TRUE(notifications.Wait(2, 30s));

    auto cpuRes = renderer.TakeCompleted(displayedIters, {}, &displayedSamples, &displayedPixels);
    ASSERT_TRUE(cpuRes.has_value());
    ASSERT_FALSE(cpuRes->error != nullptr);
    ASSERT_TRUE(cpuRes->hasColoredPixels);
    ASSERT_EQ(uint64_t{ 42 }, cpuRes->paletteVersion);
    const size_t cpuCount = static_cast<size_t>(cpuFallbackCfg.width) * cpuFallbackCfg.height;
    ASSERT_EQ(cpuCount, displayedIters.size());
    ASSERT_EQ(cpuCount, displayedPixels.size());

    // Verify worker CPU pre-coloring matches direct ColorTheme::Recolor bit-for-bit
    std::vector<uint32_t> expectedPixels(cpuCount);
    colorReq->palette.theme.Recolor(
        displayedIters, expectedPixels.data(), cpuCount,
        colorReq->palette,
        RecolorContext{ cpuFallbackCfg.fractalType, cpuFallbackCfg.width, &displayedSamples, true });
    ASSERT_TRUE(expectedPixels == displayedPixels);

    // 3. IsGpuAvailable reflects the worker's GPU state and ActiveRenderElapsedMs tracks in-flight work
    ASSERT_EQ(FractalEngine(ExecutionMode::Gpu, true).IsGpuAvailable(), renderer.IsGpuAvailable());
    ASSERT_EQ(0.0, renderer.ActiveRenderElapsedMs());
    renderer.Stop();

    Notifications n2;
    ControlledCompute controlled;
    BackgroundRenderer tracked([&] { n2.Ready(); },
        [&](const auto& cfg, auto& out, auto cancel) { return controlled.Run(cfg, out, cancel); });
    ASSERT_FALSE(tracked.IsGpuAvailable());
    FractalConfig trackCfg;
    trackCfg.width = 8;
    trackCfg.height = 8;
    tracked.Submit(trackCfg);
    ASSERT_TRUE(controlled.WaitStarted());
    const auto elapsedDeadline = std::chrono::steady_clock::now() + 250ms;
    while (tracked.ActiveRenderElapsedMs() <= 0.0 && std::chrono::steady_clock::now() < elapsedDeadline)
    {
        std::this_thread::sleep_for(1ms);
    }
    ASSERT_GT(tracked.ActiveRenderElapsedMs(), 0.0);
    controlled.Release();
    ASSERT_TRUE(n2.Wait(1));
    tracked.Stop();
}


