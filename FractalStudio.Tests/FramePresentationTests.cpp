#include "pch.h"
#include "TestHarness.h"
#include "FramePresentation.h"
#include <limits>

using namespace Fractal;

TEST_CASE(FramePresentation, GuardBandPreservesPixelSpacingAndViewportCenter)
{
    for (int width : { 64, 767, 1024 })
    {
        FractalConfig view;
        view.width = width;
        view.height = 537;
        view.zoom = 85000.0;
        view.renderStride = 4;
        view.edgeRefine = false;
        view.SetCenter(-0.7436438870371587, 0.1318259042053119);
        const auto frame = AnimationRenderConfig(view);
        ASSERT_EQ(2, frame.renderStride);
        ASSERT_TRUE(frame.edgeRefine);
        ASSERT_GT(frame.width, view.width);
        ASSERT_GT(frame.height, view.height);
        ASSERT_NEAR(3.0 / view.zoom / view.width, 3.0 / frame.zoom / frame.width, 1e-20);
        ASSERT_TRUE(frame.hpCenterX == view.hpCenterX);
        const auto t = FrameToViewport(frame, view);
        ASSERT_NEAR(1.0, t.scale, 1e-12);
        ASSERT_NEAR(-(frame.width - view.width) * 0.5, t.x, 1e-10);
        ASSERT_NEAR(-(frame.height - view.height) * 0.5, t.y, 1e-10);
        ASSERT_TRUE(FrameCoversViewport(frame, view));
        const auto restored = FrameViewport(frame, view.width, view.height);
        ASSERT_NEAR(view.zoom, restored.zoom, 1e-10);
    }
}

TEST_CASE(FramePresentation, TransformMatchesComplexCoordinateMapping)
{
    FractalConfig view;
    view.width = 768;
    view.height = 576;
    view.SetCenter(-0.75, 0.125);
    view.zoom = 10.0;
    const auto frame = AnimationRenderConfig(view);
    view.zoom *= 1.05;
    view.SetCenter(-0.748, 0.127);
    const auto t = FrameToViewport(frame, view);
    for (int px : { 5, 300, frame.width - 5 })
        for (int py : { 3, 200, frame.height - 3 })
        {
            double cx, cy, expectedX, expectedY;
            FractalEngine::ScreenToComplex(px, py, frame.width, frame.height,
                frame.CenterX(), frame.CenterY(), frame.zoom, cx, cy);
            FractalEngine::ComplexToScreen(cx, cy, view.width, view.height,
                view.CenterX(), view.CenterY(), view.zoom, expectedX, expectedY);
            ASSERT_NEAR(expectedX + 0.5, t.scale * (px + 0.5) + t.x, 1e-9);
            ASSERT_NEAR(expectedY + 0.5, t.scale * (py + 0.5) + t.y, 1e-9);
        }
}

TEST_CASE(FramePresentation, DeepZoomTranslationDoesNotCancelCenterDifferences)
{
    for (double zoom : { 1e25, 1e100, 1e200 })
    {
        FractalConfig frame;
        frame.width = 768;
        frame.height = 576;
        frame.zoom = zoom;
        frame.SetCenter(-0.75, 0.125);
        auto view = frame;
        const double step = 3.0 / zoom / frame.width;
        view.SetCenter(frame.hpCenterX + BigFloat(step * 20), frame.hpCenterY + BigFloat(step * 30));
        ASSERT_EQ(frame.CenterX(), view.CenterX()); // Both centers collapse to the same double.
        const auto t = FrameToViewport(frame, view);
        ASSERT_NEAR(1.0, t.scale, 1e-12);
        ASSERT_NEAR(-20.0, t.x, 1e-9);
        ASSERT_NEAR(30.0, t.y, 1e-9);
    }
}

TEST_CASE(FramePresentation, InterpolationIsLinearInScreenSpace)
{
    FractalConfig a;
    a.width = 768;
    a.height = 576;
    a.zoom = 1e100;
    a.SetCenter(-0.75, 0.125);
    const auto frame = AnimationRenderConfig(a);
    auto b = a;
    b.zoom *= 1.06;
    b.SetCenter(a.hpCenterX + BigFloat(3e-100 / a.width * 10), a.hpCenterY - BigFloat(3e-100 / a.width * 8));
    const auto ta = FrameToViewport(frame, a), tb = FrameToViewport(frame, b);
    for (double progress : { 0.0, 0.1, 0.5, 0.9, 1.0 })
    {
        const auto current = InterpolateCamera(a, b, progress);
        const auto t = FrameToViewport(frame, current);
        ASSERT_NEAR(ta.scale + progress * (tb.scale - ta.scale), t.scale, 1e-12);
        ASSERT_NEAR(ta.x + progress * (tb.x - ta.x), t.x, 1e-9);
        ASSERT_NEAR(ta.y + progress * (tb.y - ta.y), t.y, 1e-9);
        ASSERT_TRUE(FrameCoversViewport(frame, current));
    }
}

TEST_CASE(FramePresentation, CameraLimitsPreventBlankEdgesAndExcessiveStretch)
{
    FractalConfig start;
    start.width = 768;
    start.height = 576;
    start.zoom = 500000;
    start.SetCenter(-0.7436438870371587, 0.1318259042053119);
    const auto frame = AnimationRenderConfig(start);
    for (double zoomFactor : { 0.5, 1.0, 2.0 })
        for (double dx : { -1.0, 0.0, 1.0 })
            for (double dy : { -1.0, 0.0, 1.0 })
            {
                auto requested = start;
                requested.zoom *= zoomFactor;
                requested.SetCenter(start.hpCenterX + BigFloat(dx * 3.0 / start.zoom),
                    start.hpCenterY + BigFloat(dy * 3.0 / start.zoom));
                const auto limited = LimitCameraToFrame(frame, start, requested);
                ASSERT_TRUE(FrameCoversViewport(frame, limited));
                const auto t = FrameToViewport(frame, limited);
                ASSERT_LE(t.scale, MaxPresentationScale + 1e-9);
                for (double p : { 0.25, 0.5, 0.75 })
                    ASSERT_TRUE(FrameCoversViewport(frame, InterpolateCamera(start, limited, p)));
            }
    auto incompatible = start;
    incompatible.fractalType = FractalType::Newton;
    ASSERT_FALSE(FrameCoversViewport(frame, incompatible));
    ASSERT_EQ(start.zoom, LimitCameraToFrame(frame, start, incompatible).zoom);
}

TEST_CASE(FramePresentation, AnchorRebasePreservesTheScreenTransform)
{
    FractalConfig oldAnchor;
    oldAnchor.width = 768;
    oldAnchor.height = 576;
    oldAnchor.zoom = 1e200;
    oldAnchor.SetCenter(-0.75, 0.125);
    auto newAnchor = oldAnchor;
    newAnchor.zoom *= 1.6;
    newAnchor.SetCenter(oldAnchor.hpCenterX + BigFloat(1e-202), oldAnchor.hpCenterY - BigFloat(2e-202));
    auto view = newAnchor;
    view.zoom *= 1.03;
    view.SetCenter(newAnchor.hpCenterX + BigFloat(2e-203), newAnchor.hpCenterY + BigFloat(3e-203));
    const auto previous = FrameToViewport(oldAnchor, view);
    const auto bridge = FrameToViewport(oldAnchor, newAnchor);
    const auto current = FrameToViewport(newAnchor, view);
    ASSERT_NEAR(current.scale, previous.scale / bridge.scale, 1e-12);
    ASSERT_NEAR(current.x, previous.x - bridge.x * previous.scale / bridge.scale, 1e-9);
    ASSERT_NEAR(current.y, previous.y - bridge.y * previous.scale / bridge.scale, 1e-9);
}

TEST_CASE(FramePresentation, ExportCropsGuardBandAndPreservesFinalPixels)
{
    FractalConfig view;
    view.width = 8;
    view.height = 6;
    const auto frame = AnimationRenderConfig(view);
    std::vector<uint8_t> source(static_cast<size_t>(frame.width) * frame.height * 4);
    for (int y = 0; y < frame.height; ++y)
        for (int x = 0; x < frame.width; ++x)
        {
            const size_t i = (static_cast<size_t>(y) * frame.width + x) * 4;
            source[i] = static_cast<uint8_t>(x * 10);
            source[i + 1] = static_cast<uint8_t>(y * 10);
            source[i + 2] = 32;
            source[i + 3] = 255;
        }
    const auto snapshot = SnapshotViewport(source.data(), frame, view);
    ASSERT_EQ(static_cast<size_t>(view.width * view.height * 4), snapshot.size());
    const int padX = (frame.width - view.width) / 2, padY = (frame.height - view.height) / 2;
    for (int y = 0; y < view.height; ++y)
        for (int x = 0; x < view.width; ++x)
            for (int c = 0; c < 4; ++c)
                ASSERT_EQ(source[(static_cast<size_t>(y + padY) * frame.width + x + padX) * 4 + c],
                    snapshot[(static_cast<size_t>(y) * view.width + x) * 4 + c]);
    ASSERT_TRUE(source == SnapshotViewport(source.data(), frame, frame));
}

TEST_CASE(FramePresentation, HeavyFramesReduceCameraSpeedWithoutChangingQuality)
{
    ASSERT_EQ(1.0, PresentationZoomSpeed(1.0, 10.0));
    ASSERT_LT(PresentationZoomSpeed(1.0, 300.0), 1.0);
    ASSERT_GT(PresentationZoomSpeed(1.0, 300.0), 0.0);
    ASSERT_LE(PresentationZoomSpeed(10.0, 500.0), PresentationZoomSpeed(10.0, 100.0));
}

TEST_CASE(FramePresentation, DelayedFramesAndDirectionChangesKeepMotionCoveredAndAdvancing)
{
    for (double renderMs : { 32.0, 120.0, 400.0 })
    {
        FractalConfig requested;
        requested.width = 768;
        requested.height = 576;
        requested.zoom = 1e100;
        requested.SetCenter(-0.75, 0.125);
        auto shown = AnimationRenderConfig(requested);
        auto rendering = shown;
        auto from = requested, to = requested;
        const BigFloat targetX = requested.hpCenterX + BigFloat(3e-100 * 0.12);
        const BigFloat targetY = requested.hpCenterY + BigFloat(3e-100 * 0.05);
        double budget = 0.0;
        double maxZoom = requested.zoom;
        int accepted = 0;
        for (int tick = 0; tick < 1200; ++tick)
        {
            from = InterpolateCamera(from, to, 0.5); // Half of a 32 ms compositor segment.
            ASSERT_TRUE(FrameCoversViewport(shown, from));
            const bool inward = (tick / 400) % 2 == 0;
            auto next = requested;
            const double factor = std::exp2((inward ? 1.0 : -1.0) * PresentationZoomSpeed(1.0, renderMs) * 0.016);
            FractalEngine::StepZoomAnimation(next, targetX, targetY, factor, 0.5);
            requested = LimitCameraToFrame(shown, requested, next);
            to = requested;
            ASSERT_TRUE(FrameCoversViewport(shown, to));
            maxZoom = std::max(maxZoom, requested.zoom);
            budget += 16.0;
            if (budget >= renderMs)
            {
                budget = 0.0;
                if (FrameCoversViewport(rendering, from) && FrameCoversViewport(rendering, to))
                {
                    shown = rendering;
                    ++accepted;
                }
                rendering = AnimationRenderConfig(requested); // Latest queued request, including after a rejection.
            }
        }
        ASSERT_GT(accepted, 15);
        ASSERT_GT(maxZoom, 1.25e100);
    }
}

TEST_CASE(FramePresentation, ExportSamplesPixelCentersWithBilinearFiltering)
{
    FractalConfig frame;
    frame.width = frame.height = 2;
    auto view = frame;
    view.zoom *= 2.0;
    const std::vector<uint8_t> source{ 0, 10, 20, 255, 80, 10, 20, 255,
        160, 10, 20, 255, 240, 10, 20, 255 };
    const auto pixels = SnapshotViewport(source.data(), frame, view);
    const std::vector<uint8_t> expected{ 60, 10, 20, 255, 100, 10, 20, 255,
        140, 10, 20, 255, 180, 10, 20, 255 };
    ASSERT_TRUE(expected == pixels);
}

TEST_CASE(FramePresentation, LimitCameraToFrameHandlesNonPositiveStartMarginsWithoutNaN)
{
    FractalConfig frame;
    frame.width = 64;
    frame.height = 48;
    frame.zoom = 10.0;
    frame.SetCenter(-0.75, 0.125);

    // When `from` is already strictly outside the frame, LimitCameraToFrame snaps back to FrameViewport.
    auto strictlyOutside = frame;
    strictlyOutside.SetCenter(-0.75 - 0.1, 0.125);
    ASSERT_FALSE(FrameCoversViewport(frame, strictlyOutside));
    const auto snapped = LimitCameraToFrame(frame, strictlyOutside, strictlyOutside);
    ASSERT_TRUE(std::isfinite(snapped.CenterX()));
    ASSERT_NEAR(frame.CenterX(), snapped.CenterX(), 1e-12);

    // When `from` is already at/slightly past MaxPresentationScale (still covered by frame),
    // the scale margin `MaxPresentationScale - a.scale` is <= 0.
    auto atLimit = frame;
    atLimit.zoom = frame.zoom * (MaxPresentationScale + 1e-6);
    ASSERT_TRUE(FrameCoversViewport(frame, atLimit));

    // Zooming further in (end < start <= 0) must clamp progress to 0 (stay at `atLimit`) with no NaN.
    auto furtherIn = atLimit;
    furtherIn.zoom *= 1.5;
    const auto clampedIn = LimitCameraToFrame(frame, atLimit, furtherIn);
    ASSERT_TRUE(std::isfinite(clampedIn.zoom));
    ASSERT_NEAR(atLimit.zoom, clampedIn.zoom, 1e-12);

    // Staying at the same over-limit scale (end == start < 0) must not divide by zero.
    const auto clampedSame = LimitCameraToFrame(frame, atLimit, atLimit);
    ASSERT_TRUE(std::isfinite(clampedSame.zoom));
    ASSERT_NEAR(atLimit.zoom, clampedSame.zoom, 1e-12);

    // Zooming back out (end > start) must be allowed to recover rather than freezing at 0.
    auto zoomBackOut = atLimit;
    zoomBackOut.zoom = frame.zoom * 1.1;
    const auto recovered = LimitCameraToFrame(frame, atLimit, zoomBackOut);
    ASSERT_TRUE(std::isfinite(recovered.zoom));
    ASSERT_LT(recovered.zoom, atLimit.zoom);
}

TEST_CASE(FramePresentation, SnapshotViewportRejectsInvalidInputsAndCopiesIdentity)
{
    FractalConfig cfg;
    cfg.width = 4;
    cfg.height = 4;
    std::vector<uint8_t> source(4 * 4 * 4, 0xAB);
    const std::vector<uint8_t> zeros(4 * 4 * 4, 0);

    // Non-positive view dimensions return an empty buffer.
    auto zeroView = cfg;
    zeroView.height = 0;
    ASSERT_TRUE(SnapshotViewport(source.data(), cfg, zeroView).empty());

    // Null source or invalid frame metadata safely returns a zero-filled buffer of view dimensions.
    ASSERT_TRUE(SnapshotViewport(nullptr, cfg, cfg) == zeros);

    auto zeroFrame = cfg;
    zeroFrame.width = 0;
    ASSERT_TRUE(SnapshotViewport(source.data(), zeroFrame, cfg) == zeros);

    auto nanZoom = cfg;
    nanZoom.zoom = std::numeric_limits<double>::quiet_NaN();
    ASSERT_TRUE(SnapshotViewport(source.data(), nanZoom, cfg) == zeros);

    // Identity fast-path copies byte-for-byte.
    for (size_t i = 0; i < source.size(); ++i) source[i] = static_cast<uint8_t>(i);
    const auto copied = SnapshotViewport(source.data(), cfg, cfg);
    ASSERT_TRUE(copied == source);
}

TEST_CASE(FramePresentation, HpCenterZeroGuardsAndJuliaLimitChecks)
{
    // FrameToViewport and InterpolateCamera use the single-source hpCenterX/Y coordinate fields directly.
    FractalConfig frame;
    frame.width = 100;
    frame.height = 100;
    frame.zoom = 1.0;
    frame.SetCenter(-0.5, 0.25);

    FractalConfig moved = frame;
    moved.hpCenterX = BigFloat(-0.25);
    const auto transform = FrameToViewport(frame, moved);
    ASSERT_NEAR((-0.5 - (-0.25)) * (1.0 / 3.0) * 100.0, transform.x, 1e-9);

    const auto mid = InterpolateCamera(frame, moved, 0.5);
    ASSERT_NEAR(-0.375, mid.CenterX(), 1e-9);

    // Zero-dimension / non-positive zoom inputs do not divide by zero or produce NaN.
    FractalConfig zeroCfg = frame;
    zeroCfg.width = 0;
    const auto animZero = AnimationRenderConfig(zeroCfg);
    ASSERT_EQ(0, animZero.width);
    ASSERT_TRUE(std::isfinite(animZero.zoom));

    const auto viewZero = FrameViewport(frame, 0, 100);
    ASSERT_TRUE(std::isfinite(viewZero.zoom));

    FractalConfig zeroHeight = frame;
    zeroHeight.height = 0;
    const auto tZeroH = FrameToViewport(zeroHeight, frame);
    ASSERT_NEAR(1.0, tZeroH.scale, 1e-12);
    ASSERT_NEAR(0.0, tZeroH.x, 1e-12);
    ASSERT_NEAR(0.0, tZeroH.y, 1e-12);

    FractalConfig zeroZoom = frame;
    zeroZoom.zoom = 0.0;
    ASSERT_TRUE(std::isfinite(InterpolateCamera(zeroZoom, frame, 0.5).zoom));

    // LimitCameraToFrame rejects mismatched Julia mode or parameter.
    FractalConfig juliaFrom = frame;
    juliaFrom.juliaSet = true;
    juliaFrom.juliaX = BigFloat(-0.7);
    juliaFrom.juliaY = BigFloat(0.27);
    auto juliaReq = juliaFrom;
    juliaReq.juliaX = BigFloat(-0.4);
    juliaReq.zoom = 2.0;
    const auto limited = LimitCameraToFrame(juliaFrom, juliaFrom, juliaReq);
    ASSERT_TRUE(limited.juliaX == juliaFrom.juliaX);
    ASSERT_NEAR(juliaFrom.zoom, limited.zoom, 1e-12);
}

TEST_CASE(FramePresentation, DirectionalFrameBrakeCushionsApproachingEdgesWithoutBlockingRecovery)
{
    FractalConfig base;
    base.width = 800;
    base.height = 600;
    base.zoom = 1000.0;
    base.SetCenter(-0.75, 0.125);
    const auto frame = AnimationRenderConfig(base);

    // Well inside margins: full speed (brake == 1.0)
    auto stepIn = base;
    stepIn.zoom *= 1.01;
    ASSERT_NEAR(1.0, DirectionalFrameBrake(frame, base, stepIn), 1e-12);

    // Approaching MaxPresentationScale while still zooming in: smoothly reduced below 1.0 but > 0
    auto nearLimit = base;
    nearLimit.zoom = base.zoom * (MaxPresentationScale - 0.04);
    auto furtherIn = nearLimit;
    furtherIn.zoom *= 1.01;
    const double inwardBrake = DirectionalFrameBrake(frame, nearLimit, furtherIn);
    ASSERT_LT(inwardBrake, 0.8);
    ASSERT_GT(inwardBrake, 0.05);

    // Reversing direction (zooming out from near MaxPresentationScale): not braked
    auto zoomOut = nearLimit;
    zoomOut.zoom *= 0.99;
    ASSERT_NEAR(1.0, DirectionalFrameBrake(frame, nearLimit, zoomOut), 1e-12);

    // Closer to limit brakes more gently than further from limit (monotonic cushion)
    auto veryNearLimit = base;
    veryNearLimit.zoom = base.zoom * (MaxPresentationScale - 0.005);
    auto veryFurtherIn = veryNearLimit;
    veryFurtherIn.zoom *= 1.01;
    const double tighterBrake = DirectionalFrameBrake(frame, veryNearLimit, veryFurtherIn);
    ASSERT_LT(tighterBrake, inwardBrake);
    ASSERT_GE(tighterBrake, 0.06 - 1e-9);
}

TEST_CASE(FramePresentation, PredictAnimationRenderConfigLeadsTrajectoryWhileCoveringCurrentCamera)
{
    FractalConfig camera;
    camera.width = 1024;
    camera.height = 768;
    camera.zoom = 1e40;
    camera.SetCenter(BigFloat("-0.743643887037158704752191506114774"), BigFloat("0.131825904205311970493132056385139"));
    const BigFloat targetX = camera.hpCenterX + BigFloat(3e-40 * 0.10);
    const BigFloat targetY = camera.hpCenterY - BigFloat(3e-40 * 0.08);

    // Zooming in: predicted frame leads forward in zoom while still covering the current camera
    const auto predIn = PredictAnimationRenderConfig(camera, targetX, targetY, true, 1.5, 0.7, 0.08);
    ASSERT_TRUE(FrameCoversViewport(predIn, camera));
    const auto viewIn = FrameViewport(predIn, camera.width, camera.height);
    ASSERT_GT(viewIn.zoom, camera.zoom);
    ASSERT_LT(FrameToViewport(predIn, camera).scale, 1.0);

    // Zooming out: predicted frame leads outward in zoom while still covering the current camera
    const auto predOut = PredictAnimationRenderConfig(camera, targetX, targetY, false, 1.5, 0.7, 0.08);
    ASSERT_TRUE(FrameCoversViewport(predOut, camera));
    const auto viewOut = FrameViewport(predOut, camera.width, camera.height);
    ASSERT_LT(viewOut.zoom, camera.zoom);
    ASSERT_LE(FrameToViewport(predOut, camera).scale, MaxPresentationScale);

    // Zero lead or invalid speed cleanly falls back to AnimationRenderConfig(camera)
    const auto fallback = PredictAnimationRenderConfig(camera, targetX, targetY, true, 0.0, 1.0, 0.08);
    ASSERT_NEAR(AnimationRenderConfig(camera).zoom, fallback.zoom, 1e-12 * camera.zoom);
}

TEST_CASE(FramePresentation, ZoomMotionPacerSmoothsSpeedAndAbsorbsRenderSpikesWithoutPauses)
{
    for (double dt : { 1.0 / 60.0, 1.0 / 120.0 })
    {
        FractalConfig camera;
        camera.width = 1280;
        camera.height = 800;
        camera.zoom = 1e20;
        camera.SetCenter(BigFloat("-0.743643887037158704752191506114774"), BigFloat("0.131825904205311970493132056385139"));
        const BigFloat targetX = camera.hpCenterX + BigFloat(3e-20 * 0.08);
        const BigFloat targetY = camera.hpCenterY + BigFloat(3e-20 * 0.05);

        auto shown = AnimationRenderConfig(camera);
        auto inFlight = shown;
        double inFlightElapsedMs = 0.0;
        double currentRenderTargetMs = 30.0;

        ZoomMotionPacer pacer;
        pacer.Reset(30.0, PresentationZoomSpeed(1.5, 30.0));

        const int totalTicks = static_cast<int>(std::round(6.0 / dt)); // 6 seconds of live zoom
        int pausedTicks = 0;
        int acceptedFrames = 0;
        double prevEffectiveSpeed = 0.0;
        double maxSpeedJump = 0.0;

        for (int tick = 0; tick < totalTicks; ++tick)
        {
            const double tSec = tick * dt;
            // Inject sudden 10x render-time spikes (30ms -> 320ms -> 30ms) to verify zero dead stops.
            const bool inSpike = (tSec >= 1.5 && tSec < 2.5) || (tSec >= 4.0 && tSec < 4.6);
            const double nextRenderMs = inSpike ? 320.0 : 30.0;

            inFlightElapsedMs += dt * 1000.0;
            if (inFlightElapsedMs >= currentRenderTargetMs)
            {
                pacer.RecordFrameTurnaround(currentRenderTargetMs + 2.0);
                if (FrameCoversViewport(inFlight, camera))
                {
                    shown = inFlight;
                    ++acceptedFrames;
                }
                inFlightElapsedMs = 0.0;
                currentRenderTargetMs = nextRenderMs;
                inFlight = PredictAnimationRenderConfig(
                    camera, targetX, targetY, true,
                    std::max(0.1, pacer.currentSpeed), 0.7, pacer.PredictiveLeadSeconds());
            }

            const double probeSpeed = std::max(0.05, pacer.hasSpeed ? pacer.currentSpeed : 1.5);
            auto probe = camera;
            FractalEngine::StepZoomAnimation(probe, targetX, targetY, std::exp2(probeSpeed * dt), 0.7);
            const double brake = DirectionalFrameBrake(shown, camera, probe);
            const double speed = pacer.AdvanceSpeed(1.5, dt, inFlightElapsedMs, brake);

            auto next = camera;
            FractalEngine::StepZoomAnimation(next, targetX, targetY, std::exp2(speed * dt), 0.7);
            const double prevZoom = camera.zoom;
            camera = LimitCameraToFrame(shown, camera, next);
            ASSERT_TRUE(FrameCoversViewport(shown, camera));

            const double actualLogRate = std::log2(camera.zoom / prevZoom) / dt;
            if (actualLogRate < 0.02) ++pausedTicks;
            if (tick > 0)
            {
                maxSpeedJump = std::max(maxSpeedJump, std::abs(actualLogRate - prevEffectiveSpeed));
            }
            prevEffectiveSpeed = actualLogRate;
        }

        ASSERT_EQ(0, pausedTicks);
        ASSERT_GT(acceptedFrames, 40);
        ASSERT_GT(camera.zoom, 1e20 * 20.0);
        // Smooth motion: no single VSync jumps velocity abruptly even across 10x render spikes.
        ASSERT_LT(maxSpeedJump, 0.25);
    }

    // Verify downward deceleration slews smoothly over tauDown when boundaryBrake == 1.0
    // (does not snap instantaneously), while still following boundaryBrake downward promptly.
    {
        ZoomMotionPacer decel;
        decel.Reset(16.0, 3.0);
        const double afterOneTick = decel.AdvanceSpeed(0.5, 1.0 / 60.0, 0.0, 1.0);
        ASSERT_LT(afterOneTick, 3.0);
        ASSERT_GT(afterOneTick, 2.0); // Smooth ~80ms slew, not an instant drop to 0.5
        const double afterTwoTicks = decel.AdvanceSpeed(0.5, 1.0 / 60.0, 0.0, 1.0);
        ASSERT_LT(afterTwoTicks, afterOneTick);
        ASSERT_GT(afterTwoTicks, 0.5);

        // Approaching a coverage boundary still brakes immediately so inertia cannot hit the wall.
        ZoomMotionPacer braked;
        braked.Reset(16.0, 2.0);
        const double brakedSpeed = braked.AdvanceSpeed(2.0, 1.0 / 60.0, 0.0, 0.30);
        ASSERT_NEAR(0.60, brakedSpeed, 1e-6);
    }
}

TEST_CASE(FramePresentation, GuardBandAtMinZoomRendersExactUnclippedCoordinates)
{
    FractalEngine engine;
    for (bool julia : { false, true })
    {
        FractalConfig view;
        view.width = 40;
        view.height = 30;
        view.zoom = FractalEngine::MinZoom;
        view.maxIterations = 120;
        view.smooth = true;
        view.renderStride = 1;
        view.edgeRefine = false;
        view.SetCenter(-0.5, 0.1);
        view.juliaSet = julia;
        if (julia)
        {
            view.juliaX = BigFloat(-0.7);
            view.juliaY = BigFloat(0.27015);
        }

        // Guard-band animation frame extends beyond viewport so frame.zoom < MinZoom.
        FractalConfig frame = AnimationRenderConfig(view);
        frame.renderStride = 1;
        frame.edgeRefine = false;
        ASSERT_LT(frame.zoom, FractalEngine::MinZoom);
        ASSERT_GT(frame.width, view.width);
        ASSERT_GT(frame.height, view.height);

        // Render both and verify the central viewport crop of `frame` matches `view` pixel-for-pixel
        // without MinZoom clamping scale distortion.
        std::vector<float> viewIters, frameIters;
        engine.Compute(view, viewIters);
        engine.Compute(frame, frameIters);

        const int padX = (frame.width - view.width) / 2;
        const int padY = (frame.height - view.height) / 2;
        ASSERT_EQ(view.width + 2 * padX, frame.width);
        ASSERT_EQ(view.height + 2 * padY, frame.height);

        for (int y = 0; y < view.height; ++y)
        {
            for (int x = 0; x < view.width; ++x)
            {
                const float vView = viewIters[static_cast<size_t>(y) * view.width + x];
                const float vFrame = frameIters[static_cast<size_t>(y + padY) * frame.width + (x + padX)];
                ASSERT_NEAR(vView, vFrame, 1e-3f);
            }
        }

        // Guard-band animation frame must preserve the viewport's canonical DEM scale (no start/stop exposure pop),
        // and FrameViewport must clear the transient override back to 0.
        ASSERT_GT(frame.demSpanOverride, 0.0);
        ASSERT_NEAR(ComputeDemLogRefStep(view), ComputeDemLogRefStep(frame), 1e-12);
        const FractalConfig restored = FrameViewport(frame, view.width, view.height);
        ASSERT_EQ(0.0, restored.demSpanOverride);
        ASSERT_NEAR(ComputeDemLogRefStep(view), ComputeDemLogRefStep(restored), 1e-12);
    }
}

TEST_CASE(FramePresentation, HiDpiScalingAndDipTransformPreserveCursorLock)
{
    // SanitizeRasterizationScale falls back to 1.0 on non-finite or out-of-range scales.
    ASSERT_NEAR(1.0, SanitizeRasterizationScale(0.0), 1e-12);
    ASSERT_NEAR(1.0, SanitizeRasterizationScale(-1.5), 1e-12);
    ASSERT_NEAR(1.0, SanitizeRasterizationScale(std::numeric_limits<double>::quiet_NaN()), 1e-12);
    ASSERT_NEAR(1.0, SanitizeRasterizationScale(std::numeric_limits<double>::infinity()), 1e-12);
    ASSERT_NEAR(1.5, SanitizeRasterizationScale(1.5), 1e-12);

    // DipToPhysicalPixels rounds to nearest physical pixel and enforces floor/ceiling bounds safely.
    ASSERT_EQ(1200, DipToPhysicalPixels(800.0, 1.5));
    ASSERT_EQ(1201, DipToPhysicalPixels(800.4, 1.5));
    ASSERT_EQ(1600, DipToPhysicalPixels(800.0, 2.0));
    ASSERT_EQ(64, DipToPhysicalPixels(10.0, 1.5, 64));
    ASSERT_EQ(64, DipToPhysicalPixels(-100.0, 1.5, 64));
    ASSERT_EQ(64, DipToPhysicalPixels(std::numeric_limits<double>::quiet_NaN(), 1.5, 64));
    ASSERT_EQ(65536, DipToPhysicalPixels(1e20, 2.0));
    ASSERT_EQ(65536, DipToPhysicalPixels(std::numeric_limits<double>::max(), 2.0));

    for (double scale : { 1.0, 1.25, 1.5, 1.75, 2.0 })
    {
        const double dipW = 800.0;
        const double dipH = 600.0;
        FractalConfig view;
        view.width = DipToPhysicalPixels(dipW, scale);
        view.height = DipToPhysicalPixels(dipH, scale);
        view.zoom = 12.5;
        view.SetCenter(-0.745, 0.1125);

        // Guard-band animation frame transformed to DIP coordinates places pixel centers at exact DIPs.
        const auto frame = AnimationRenderConfig(view);
        auto movedView = view;
        movedView.zoom *= 1.08;
        movedView.SetCenter(-0.742, 0.114);

        const auto tDip = FrameToDipViewport(frame, movedView, scale);
        const double imageDipW = PhysicalToDip(frame.width, scale);
        const double imageDipH = PhysicalToDip(frame.height, scale);
        ASSERT_NEAR(frame.width / scale, imageDipW, 1e-12);
        ASSERT_NEAR(frame.height / scale, imageDipH, 1e-12);

        for (int px : { 10, frame.width / 2, frame.width - 10 })
        {
            for (int py : { 10, frame.height / 2, frame.height - 10 })
            {
                double cx = 0.0, cy = 0.0, viewPx = 0.0, viewPy = 0.0;
                FractalEngine::ScreenToComplex(px, py, frame.width, frame.height,
                    frame.CenterX(), frame.CenterY(), frame.zoom, cx, cy);
                FractalEngine::ComplexToScreen(cx, cy, movedView.width, movedView.height,
                    movedView.CenterX(), movedView.CenterY(), movedView.zoom, viewPx, viewPy);

                // Local DIP coordinate inside Image(Width=imageDipW, Height=imageDipH)
                const double localDipX = ((px + 0.5) / frame.width) * imageDipW;
                const double localDipY = ((py + 0.5) / frame.height) * imageDipH;
                const double screenDipX = tDip.scale * localDipX + tDip.x;
                const double screenDipY = tDip.scale * localDipY + tDip.y;

                ASSERT_NEAR(PhysicalToDip(viewPx + 0.5, scale), screenDipX, 1e-9);
                ASSERT_NEAR(PhysicalToDip(viewPy + 0.5, scale), screenDipY, 1e-9);
            }
        }

        // Cursor zoom pivot lock: zooming at DIP point (237.5, 411.25) keeps the same complex point under the cursor.
        const double cursorDipX = 237.5;
        const double cursorDipY = 411.25;
        const double pivotPx = DipCanvasToPhysicalPixelCenter(cursorDipX, scale);
        const double pivotPy = DipCanvasToPhysicalPixelCenter(cursorDipY, scale);

        double beforeCx = 0.0, beforeCy = 0.0;
        FractalEngine::ScreenToComplex(pivotPx, pivotPy, view.width, view.height,
            view.CenterX(), view.CenterY(), view.zoom, beforeCx, beforeCy);

        auto zoomed = view;
        FractalEngine::ZoomViewport(zoomed, 1.25, pivotPx, pivotPy);

        double afterCx = 0.0, afterCy = 0.0;
        FractalEngine::ScreenToComplex(pivotPx, pivotPy, zoomed.width, zoomed.height,
            zoomed.CenterX(), zoomed.CenterY(), zoomed.zoom, afterCx, afterCy);

        ASSERT_NEAR(beforeCx, afterCx, 1e-12);
        ASSERT_NEAR(beforeCy, afterCy, 1e-12);
    }

    // DipDeltaToPhysical, DipCanvasToPhysicalCanvas, and PhysicalToDip handle non-finite inputs and invalid scale safely.
    const double nanVal = std::numeric_limits<double>::quiet_NaN();
    const double infVal = std::numeric_limits<double>::infinity();
    ASSERT_NEAR(15.0, DipDeltaToPhysical(10.0, 1.5), 1e-12);
    ASSERT_NEAR(10.0, DipDeltaToPhysical(10.0, -2.0), 1e-12);
    ASSERT_EQ(0.0, DipDeltaToPhysical(nanVal, 1.5));
    ASSERT_EQ(0.0, DipDeltaToPhysical(infVal, 1.5));
    ASSERT_EQ(0.0, DipCanvasToPhysicalCanvas(nanVal, 1.5));
    ASSERT_EQ(0.0, PhysicalToDip(nanVal, 1.5));
    ASSERT_NEAR(20.0, PhysicalToDip(20.0, 0.0), 1e-12);
}

TEST_CASE(FramePresentation, InterpolateCameraNaNAndSpatialBrakingAndPacerEdgeCases)
{
    FractalConfig from;
    from.width = 800;
    from.height = 600;
    from.zoom = 10.0;
    from.SetCenter(-0.75, 0.125);

    FractalConfig to = from;
    to.zoom = 20.0;
    to.SetCenter(-0.70, 0.175);

    const double nanVal = std::numeric_limits<double>::quiet_NaN();
    const double infVal = std::numeric_limits<double>::infinity();

    // NaN / -inf / <=0 progress must return `from` without propagating NaN; +inf / >=1 returns `to`.
    const auto interpNaN = InterpolateCamera(from, to, nanVal);
    ASSERT_TRUE(std::isfinite(interpNaN.zoom));
    ASSERT_NEAR(from.zoom, interpNaN.zoom, 1e-12);
    ASSERT_NEAR(from.CenterX(), interpNaN.CenterX(), 1e-12);
    ASSERT_NEAR(from.CenterY(), interpNaN.CenterY(), 1e-12);

    const auto interpNegInf = InterpolateCamera(from, to, -infVal);
    ASSERT_NEAR(from.zoom, interpNegInf.zoom, 1e-12);
    ASSERT_NEAR(from.CenterX(), interpNegInf.CenterX(), 1e-12);

    const auto interpPosInf = InterpolateCamera(from, to, infVal);
    ASSERT_NEAR(to.zoom, interpPosInf.zoom, 1e-12);
    ASSERT_NEAR(to.CenterX(), interpPosInf.CenterX(), 1e-12);

    // DirectionalFrameBrake cushions spatial panning near left/right/top/bottom guard-band edges without blocking recovery.
    const auto frame = AnimationRenderConfig(from);
    const double spanX = 3.0 / from.zoom;
    const double step = spanX / from.width;
    const double halfPadPx = (frame.width - from.width) * 0.5;

    auto nearRightEdge = from;
    nearRightEdge.SetCenter(from.CenterX() + (halfPadPx - 8.0) * step, from.CenterY());
    ASSERT_TRUE(FrameCoversViewport(frame, nearRightEdge));

    auto panFurtherRight = nearRightEdge;
    panFurtherRight.SetCenter(nearRightEdge.CenterX() + 4.0 * step, nearRightEdge.CenterY());
    const double edgeBrake = DirectionalFrameBrake(frame, nearRightEdge, panFurtherRight);
    ASSERT_LT(edgeBrake, 0.8);
    ASSERT_GT(edgeBrake, 0.05);

    auto panBackLeft = nearRightEdge;
    panBackLeft.SetCenter(nearRightEdge.CenterX() - 4.0 * step, nearRightEdge.CenterY());
    ASSERT_NEAR(1.0, DirectionalFrameBrake(frame, nearRightEdge, panBackLeft), 1e-12);

    // PredictAnimationRenderConfig halves lead factor when an aggressive pan target exceeds immediate margin,
    // and still covers the current camera.
    const BigFloat farTargetX = from.hpCenterX + BigFloat(spanX * 5.0);
    const BigFloat farTargetY = from.hpCenterY - BigFloat(spanX * 4.0);
    const auto predExtreme = PredictAnimationRenderConfig(from, farTargetX, farTargetY, true, 4.0, 1.0, 0.25);
    ASSERT_TRUE(FrameCoversViewport(predExtreme, from));

    // ZoomMotionPacer sanitizes NaN/negative inputs and clamps PredictiveLeadSeconds.
    ZoomMotionPacer pacer;
    pacer.Reset(nanVal, -5.0);
    ASSERT_NEAR(16.0, pacer.smoothedRenderMs, 1e-12);
    ASSERT_FALSE(pacer.hasRenderEstimate);
    ASSERT_FALSE(pacer.hasSpeed);

    pacer.RecordFrameTurnaround(nanVal);
    pacer.RecordFrameTurnaround(-10.0);
    ASSERT_FALSE(pacer.hasRenderEstimate);

    pacer.RecordFrameTurnaround(10000.0); // Clamped to 5000 ms
    ASSERT_NEAR(5000.0, pacer.smoothedRenderMs, 1e-12);
    ASSERT_NEAR(0.20, pacer.PredictiveLeadSeconds(), 1e-12);

    const double safeSpeed = pacer.AdvanceSpeed(nanVal, nanVal, nanVal, nanVal);
    ASSERT_TRUE(std::isfinite(safeSpeed));
    ASSERT_EQ(0.0, safeSpeed);
}
