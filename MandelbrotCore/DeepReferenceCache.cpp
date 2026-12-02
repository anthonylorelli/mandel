#include "DeepReferenceCache.h"
#include "FractalFormulas.h"
#include "ViewportTransform.h"
#include <algorithm>
#include <cmath>

namespace Mandelbrot
{
    namespace
    {
        constexpr double kReferenceBailoutRadius2 = 16.0;

        int ExtendIterationTarget(int iterBudget) noexcept
        {
            return std::max(iterBudget + 256, iterBudget + iterBudget / 8);
        }

        int ComputeEffectiveRefLen(int maxIter, int orbitLen, bool escaped) noexcept
        {
            if (!escaped && orbitLen >= maxIter && orbitLen <= maxIter * 4 + 1024)
            {
                return orbitLen;
            }
            return std::min(orbitLen, maxIter);
        }
    }

    void DeepReferenceCache::SetMovieHint(
        double maxZoom,
        const BigFloat* anchorX,
        const BigFloat* anchorY) noexcept
    {
        if (std::isfinite(maxZoom) && maxZoom >= 16.0)
        {
            const double clampedMax = ClampRenderZoom(maxZoom);
            const int rawLimbs = static_cast<int>(std::ceil((std::log2(std::max(1.0, clampedMax)) + 96.0) / 32.0));
            m_minActiveLimbs = std::clamp((rawLimbs + 1) & ~1, 4, BigFloat::N);
        }
        else
        {
            m_minActiveLimbs = 0;
        }

        if (anchorX && anchorY)
        {
            m_hasPreferredAnchor = true;
            m_anchorX = *anchorX;
            m_anchorY = *anchorY;
        }
        else
        {
            m_hasPreferredAnchor = false;
            m_anchorX.SetZero();
            m_anchorY.SetZero();
        }
    }

    void DeepReferenceCache::ClearMovieHint() noexcept
    {
        m_minActiveLimbs = 0;
        m_hasPreferredAnchor = false;
        m_anchorX.SetZero();
        m_anchorY.SetZero();
        m_preparedStepX = 0.0;
        m_preparedSpanX = 0.0;
        m_preparedSpanY = 0.0;
    }

    void DeepReferenceCache::Invalidate() noexcept
    {
        m_hasCachedOrbit = false;
        m_cachedRefLen = 0;
        m_cachedMaxIter = 0;
        m_cachedSearchZoom = 0.0;
        m_cachedEscaped = false;
        m_cachedMandelbrotBla = {};
        m_cachedBlaVersion = 0;
        m_cachedBlaRefLen = 0;
        m_cachedBlaCMax = 0.0;
        m_preparedStepX = 0.0;
        m_preparedSpanX = 0.0;
        m_preparedSpanY = 0.0;
    }

    void DeepReferenceCache::Prepare(
        const FractalConfig& config,
        ExecutionMode executionMode,
        const std::atomic<bool>* cancelToken)
    {
        const auto& desc = GetFractalDescriptor(config.fractalType);
        const bool gpuEarlyPerturb = (executionMode == ExecutionMode::Gpu) && desc.supportsGpuPerturb;
        const double minZoom = gpuEarlyPerturb ? 16.0 : DeepZoomThreshold;
        if (config.width <= 0 || config.height <= 0 || config.juliaSet ||
            config.zoom < minZoom || desc.isNewtonBasin)
        {
            return;
        }

        DeepReferenceState unusedState{};
        if (Ensure(config, config.hpCenterX, config.hpCenterY, executionMode, unusedState, cancelToken))
        {
            const auto vt = ViewportTransform::FromRenderConfig(config);
            m_preparedSpanX = vt.spanX;
            m_preparedSpanY = vt.spanY;
            m_preparedStepX = vt.step;
        }
    }

    int DeepReferenceCache::StepBigFloatOrbit(
        FractalType type,
        bool hasDualMemory,
        const BigFloat& cRefX,
        const BigFloat& cRefY,
        int startM,
        int targetMaxIter,
        BigFloat& ioZx,
        BigFloat& ioZy,
        std::vector<ComplexOrbitPoint>& outOrbit,
        bool& outEscaped,
        int orbitLimbs,
        const std::atomic<bool>* cancelToken)
    {
        if (static_cast<int>(outOrbit.size()) <= targetMaxIter)
        {
            outOrbit.resize(static_cast<size_t>(targetMaxIter) + 1);
        }

        int len = startM;
        outEscaped = false;
        BigFloat prevZx(0.0);
        BigFloat prevZy(0.0);
        const BigFloat phoenixC(0.5667);
        const BigFloat phoenixHalf(0.5);
        if (hasDualMemory && startM == 0)
        {
            ioZx = cRefY;
            ioZy = cRefX;
        }

        for (int m = startM; m <= targetMaxIter; ++m)
        {
            if (cancelToken && cancelToken->load(std::memory_order_relaxed))
            {
                return len;
            }

            const double rx = ioZx.ToDouble();
            const double ry = ioZy.ToDouble();
            outOrbit[m] = { rx, ry };
            len = m;

            if (rx * rx + ry * ry > kReferenceBailoutRadius2)
            {
                outEscaped = true;
                break;
            }
            if (m == targetMaxIter)
            {
                break;
            }

            const BigFloat Zx2 = ioZx.Sqr(orbitLimbs);
            const BigFloat Zy2 = ioZy.Sqr(orbitLimbs);
            const BigFloat Zxy = ioZx.Mul(ioZy, orbitLimbs);
            const BigFloat twoZxy = Zxy.Add(Zxy, orbitLimbs);

            switch (type)
            {
            case FractalType::Mandelbrot:
                ioZy = twoZxy.Add(cRefY, orbitLimbs);
                ioZx = Zx2.Sub(Zy2, orbitLimbs).Add(cRefX, orbitLimbs);
                break;
            case FractalType::BurningShip:
                ioZy = (-twoZxy.Abs()).Add(cRefY, orbitLimbs);
                ioZx = Zx2.Sub(Zy2, orbitLimbs).Add(cRefX, orbitLimbs);
                break;
            case FractalType::Tricorn:
                ioZy = (-twoZxy).Add(cRefY, orbitLimbs);
                ioZx = Zx2.Sub(Zy2, orbitLimbs).Add(cRefX, orbitLimbs);
                break;
            case FractalType::Celtic:
                ioZy = twoZxy.Add(cRefY, orbitLimbs);
                ioZx = Zx2.Sub(Zy2, orbitLimbs).Abs().Add(cRefX, orbitLimbs);
                break;
            case FractalType::Buffalo:
                ioZy = (-twoZxy.Abs()).Add(cRefY, orbitLimbs);
                ioZx = Zx2.Sub(Zy2, orbitLimbs).Abs().Add(cRefX, orbitLimbs);
                break;
            case FractalType::CubicMultibrot:
            {
                const BigFloat threeZx2 = Zx2.Add(Zx2, orbitLimbs).Add(Zx2, orbitLimbs);
                const BigFloat threeZy2 = Zy2.Add(Zy2, orbitLimbs).Add(Zy2, orbitLimbs);
                const BigFloat nextZx = ioZx.Mul(Zx2.Sub(threeZy2, orbitLimbs), orbitLimbs).Add(cRefX, orbitLimbs);
                const BigFloat nextZy = ioZy.Mul(threeZx2.Sub(Zy2, orbitLimbs), orbitLimbs).Add(cRefY, orbitLimbs);
                ioZx = nextZx;
                ioZy = nextZy;
                break;
            }
            case FractalType::Phoenix:
            {
                const BigFloat nextZx = Zx2.Sub(Zy2, orbitLimbs).Add(phoenixC, orbitLimbs).Sub(prevZx.Mul(phoenixHalf, orbitLimbs), orbitLimbs);
                const BigFloat nextZy = twoZxy.Sub(prevZy.Mul(phoenixHalf, orbitLimbs), orbitLimbs);
                prevZx = ioZx;
                prevZy = ioZy;
                ioZx = nextZx;
                ioZy = nextZy;
                break;
            }
            case FractalType::Newton:
                break;
            }
        }
        return len;
    }

    bool DeepReferenceCache::TryReuseOrExtendOrbit(
        const EnsureContext& ctx,
        double& outRefPosX,
        double& outRefPosY,
        int& outBestRefLen,
        const std::atomic<bool>* cancelToken,
        bool& outCanceled)
    {
        outCanceled = false;
        if (!m_hasCachedOrbit ||
            m_cachedType != ctx.type ||
            m_cachedActiveLimbs < ctx.activeLimbs ||
            m_cachedOrbit.empty())
        {
            return false;
        }

        const double diffX = (m_cachedRefX - *ctx.centerX).ToDouble();
        const double diffY = (m_cachedRefY - *ctx.centerY).ToDouble();

        if (!m_cachedEscaped &&
            std::abs(diffX) <= ctx.maxReuseDiffX &&
            std::abs(diffY) <= ctx.maxReuseDiffY &&
            (!ctx.hasDualMemory || ctx.maxIter <= m_cachedMaxIter))
        {
            if (ctx.maxIter > m_cachedMaxIter)
            {
                const int targetExtendIter = ExtendIterationTarget(ctx.maxIter);
                bool escapedNow = false;
                m_cachedRefLen = StepBigFloatOrbit(
                    ctx.type,
                    ctx.hasDualMemory,
                    m_cachedRefX,
                    m_cachedRefY,
                    m_cachedMaxIter,
                    targetExtendIter,
                    m_cachedEndZx,
                    m_cachedEndZy,
                    m_cachedOrbit,
                    escapedNow,
                    m_cachedActiveLimbs,
                    cancelToken);
                if (cancelToken && cancelToken->load(std::memory_order_relaxed))
                {
                    m_hasCachedOrbit = false;
                    outCanceled = true;
                    return false;
                }
                m_cachedMaxIter = targetExtendIter;
                m_cachedEscaped = escapedNow;
                if (escapedNow) m_cachedSearchZoom = 0.0;
                ++m_cachedOrbitVersion;
            }

            if (!m_cachedEscaped || m_cachedRefLen >= ctx.maxIter)
            {
                outRefPosX = ctx.centerPosX + diffX / ctx.stepX;
                outRefPosY = ctx.centerPosY - diffY / ctx.stepY;
                outBestRefLen = ComputeEffectiveRefLen(ctx.maxIter, m_cachedRefLen, m_cachedEscaped);
                return true;
            }
        }
        else if (m_cachedEscaped &&
                 std::abs(diffX) <= ctx.maxReuseDiffX &&
                 std::abs(diffY) <= ctx.maxReuseDiffY &&
                 (m_cachedRefLen >= ctx.maxIter ||
                  (m_cachedSearchZoom > 0.0 &&
                   (ctx.samePreparedGrid ||
                    (ctx.clampedZoom >= m_cachedSearchZoom * 0.50 &&
                     ctx.clampedZoom <= m_cachedSearchZoom * 2.00)))))
        {
            // Reuse the best reference orbit already found for this exterior neighborhood across consecutive
            // zoom frames and bands so we don't re-run the 8x8 search and 1024-bit BigFloat orbits.
            outRefPosX = ctx.centerPosX + diffX / ctx.stepX;
            outRefPosY = ctx.centerPosY - diffY / ctx.stepY;
            outBestRefLen = std::min(m_cachedRefLen, ctx.maxIter);
            return true;
        }

        return false;
    }

    bool DeepReferenceCache::ComputeInitialReferenceOrbit(
        const EnsureContext& ctx,
        int initTargetMaxIter,
        int freshLimbs,
        CandidateOrbitState& outCandidate,
        const std::atomic<bool>* cancelToken)
    {
        outCandidate.refCx = *ctx.centerX;
        outCandidate.refCy = *ctx.centerY;
        outCandidate.endZx.SetZero();
        outCandidate.endZy.SetZero();
        outCandidate.refPosX = ctx.centerPosX;
        outCandidate.refPosY = ctx.centerPosY;
        outCandidate.orbitLen = 0;
        outCandidate.computedMaxIter = initTargetMaxIter;
        outCandidate.activeLimbs = freshLimbs;
        outCandidate.searchZoom = 0.0;
        outCandidate.escaped = false;

        const double cachedDiffX = m_hasCachedOrbit ? (m_cachedRefX - *ctx.centerX).ToDouble() : 1e300;
        const double cachedDiffY = m_hasCachedOrbit ? (m_cachedRefY - *ctx.centerY).ToDouble() : 1e300;

        // Reuse the cached orbit as our starting reference if it is at the current center or still well within the central viewport
        if (m_hasCachedOrbit &&
            m_cachedType == ctx.type &&
            m_cachedActiveLimbs >= ctx.activeLimbs &&
            !m_cachedOrbit.empty() &&
            (!ctx.hasDualMemory || ctx.maxIter <= m_cachedMaxIter) &&
            ((m_cachedRefX == *ctx.centerX && m_cachedRefY == *ctx.centerY) ||
             (std::abs(cachedDiffX) <= ctx.maxReuseDiffX && std::abs(cachedDiffY) <= ctx.maxReuseDiffY)))
        {
            if (!m_cachedEscaped && ctx.maxIter > m_cachedMaxIter)
            {
                const int targetExtendIter = ExtendIterationTarget(ctx.maxIter);
                m_cachedRefLen = StepBigFloatOrbit(
                    ctx.type,
                    ctx.hasDualMemory,
                    m_cachedRefX,
                    m_cachedRefY,
                    m_cachedMaxIter,
                    targetExtendIter,
                    m_cachedEndZx,
                    m_cachedEndZy,
                    m_cachedOrbit,
                    m_cachedEscaped,
                    m_cachedActiveLimbs,
                    cancelToken);
                if (cancelToken && cancelToken->load(std::memory_order_relaxed))
                {
                    m_hasCachedOrbit = false;
                    return false;
                }
                m_cachedMaxIter = targetExtendIter;
                if (m_cachedEscaped) m_cachedSearchZoom = 0.0;
                ++m_cachedOrbitVersion;
            }
            outCandidate.refCx = m_cachedRefX;
            outCandidate.refCy = m_cachedRefY;
            outCandidate.refPosX = ctx.centerPosX + cachedDiffX / ctx.stepX;
            outCandidate.refPosY = ctx.centerPosY - cachedDiffY / ctx.stepY;
            outCandidate.orbitLen = m_cachedRefLen;
            outCandidate.endZx = m_cachedEndZx;
            outCandidate.endZy = m_cachedEndZy;
            outCandidate.escaped = m_cachedEscaped;
            outCandidate.computedMaxIter = m_cachedMaxIter;
            outCandidate.activeLimbs = m_cachedActiveLimbs;
            outCandidate.searchZoom = m_cachedSearchZoom;
        }
        else
        {
            // For fixed-target zoom movies, anchor the reference orbit directly on the final
            // zoom target once it lies inside the viewport so it stays reusable for all deeper frames.
            if (m_hasPreferredAnchor)
            {
                const double anchorDiffX = (m_anchorX - *ctx.centerX).ToDouble();
                const double anchorDiffY = (m_anchorY - *ctx.centerY).ToDouble();
                if (std::abs(anchorDiffX) <= ctx.spanX * 0.45 && std::abs(anchorDiffY) <= ctx.spanY * 0.45)
                {
                    outCandidate.refCx = m_anchorX;
                    outCandidate.refCy = m_anchorY;
                    outCandidate.refPosX = ctx.centerPosX + anchorDiffX / ctx.stepX;
                    outCandidate.refPosY = ctx.centerPosY - anchorDiffY / ctx.stepY;
                }
            }

            // Invalidate cached orbit flag before overwriting m_cachedOrbit in place so
            // any cancellation before commit cannot pair the new orbit with stale metadata.
            m_hasCachedOrbit = false;
            outCandidate.endZx.SetZero();
            outCandidate.endZy.SetZero();
            outCandidate.orbitLen = StepBigFloatOrbit(
                ctx.type,
                ctx.hasDualMemory,
                outCandidate.refCx,
                outCandidate.refCy,
                0,
                initTargetMaxIter,
                outCandidate.endZx,
                outCandidate.endZy,
                m_cachedOrbit,
                outCandidate.escaped,
                freshLimbs,
                cancelToken);
            ++m_cachedOrbitVersion;
            outCandidate.computedMaxIter = initTargetMaxIter;
            outCandidate.activeLimbs = freshLimbs;
            outCandidate.searchZoom = 0.0;
        }

        if (cancelToken && cancelToken->load(std::memory_order_relaxed))
        {
            m_hasCachedOrbit = false;
            return false;
        }
        return true;
    }

    bool DeepReferenceCache::SearchBestCandidate8x8(
        const EnsureContext& ctx,
        int initTargetMaxIter,
        int freshLimbs,
        CandidateOrbitState& ioCandidate,
        const std::atomic<bool>* cancelToken)
    {
        if (ioCandidate.orbitLen >= ctx.maxIter || ctx.width < 4 || ctx.height < 4)
        {
            return true;
        }

        // If the center reference orbit escaped before maxIter, probe an 8x8 sample grid across the viewport
        // (up to 2 upgrades) to find a reference pixel genuinely inside the |z| < 2 disk (mod2 < 4.0) at m == bestOrbitLen.
        std::vector<ComplexOrbitPoint> candidateOrbit(static_cast<size_t>(initTargetMaxIter) + 1);
        constexpr int gridN = 8;
        constexpr int gridTotal = gridN * gridN;

        for (int attempt = 0; attempt < 2 && ioCandidate.orbitLen < ctx.maxIter; ++attempt)
        {
            double candMod2[gridTotal];
            int candPxArr[gridTotal];
            int candPyArr[gridTotal];
            for (int g = 0; g < gridTotal; ++g)
            {
                candMod2[g] = 4.0;
                candPxArr[g] = -1;
                candPyArr[g] = -1;
            }
            const ComplexOrbitPoint* orbitPtr = m_cachedOrbit.data();
            const int curRefLen = ioCandidate.orbitLen;
            const double curRefPosX = ioCandidate.refPosX;
            const double curRefPosY = ioCandidate.refPosY;

            #pragma omp parallel for schedule(dynamic, 1)
            for (int g = 0; g < gridTotal; ++g)
            {
                if (cancelToken && cancelToken->load(std::memory_order_relaxed)) continue;
                const int gy = g / gridN;
                const int gx = g % gridN;
                const int spy = ((2 * gy + 1) * ctx.height) / (2 * gridN);
                const int spx = ((2 * gx + 1) * ctx.width) / (2 * gridN);
                const double dcy = (curRefPosY - static_cast<double>(spy)) * ctx.stepY;
                const double dcx = (static_cast<double>(spx) - curRefPosX) * ctx.stepX;
                if (dcx == 0.0 && dcy == 0.0) continue;

                if (ctx.type == FractalType::Mandelbrot)
                {
                    double dx = 0.0, dy = 0.0;
                    int m = 0;
                    int iter = 0;
                    while (iter < ctx.maxIter)
                    {
                        const double rx = orbitPtr[m].x;
                        const double ry = orbitPtr[m].y;
                        const double zx = rx + dx;
                        const double zy = ry + dy;
                        const double mod2 = zx * zx + zy * zy;
                        if (!std::isfinite(mod2) || mod2 > kReferenceBailoutRadius2) break;
                        if (m == curRefLen)
                        {
                            if (mod2 < 4.0)
                            {
                                candMod2[g] = mod2;
                                candPxArr[g] = spx;
                                candPyArr[g] = spy;
                            }
                            break;
                        }
                        if (m > 0 && detail::ShouldRebaseScaled(rx, ry, dx, dy))
                        {
                            dx = zx;
                            dy = zy;
                            m = 0;
                            continue;
                        }
                        const double sx = rx + zx;
                        const double sy = ry + zy;
                        const double nextDx = sx * dx - sy * dy + dcx;
                        dy = sx * dy + sy * dx + dcy;
                        dx = nextDx;
                        ++m;
                        ++iter;
                    }
                }
                else
                {
                    double dx = ctx.hasDualMemory ? dcy : 0.0;
                    double dy = ctx.hasDualMemory ? dcx : 0.0;
                    double prevDx = 0.0;
                    double prevDy = 0.0;
                    int m = 0;
                    int iter = 0;

                    while (iter < ctx.maxIter)
                    {
                        const double rx = orbitPtr[m].x;
                        const double ry = orbitPtr[m].y;
                        const double zx = rx + dx;
                        const double zy = ry + dy;
                        const double mod2 = zx * zx + zy * zy;

                        if (!std::isfinite(mod2) || mod2 > kReferenceBailoutRadius2)
                        {
                            break;
                        }

                        if (m == curRefLen)
                        {
                            if (mod2 < 4.0)
                            {
                                candMod2[g] = mod2;
                                candPxArr[g] = spx;
                                candPyArr[g] = spy;
                            }
                            break;
                        }

                        if (!ctx.hasDualMemory && m > 0 && detail::ShouldRebaseScaled(rx, ry, dx, dy))
                        {
                            dx = zx;
                            dy = zy;
                            m = 0;
                            continue;
                        }

                        detail::StepPerturbationDelta(
                            ctx.type, rx, ry, zx, zy, dcx, dcy, dx, dy, prevDx, prevDy);

                        ++m;
                        ++iter;
                    }
                }
            }

            if (cancelToken && cancelToken->load(std::memory_order_relaxed))
            {
                m_hasCachedOrbit = false;
                return false;
            }

            int nextCandPx = -1;
            int nextCandPy = -1;
            double minMod2AtRefEnd = 4.0;
            for (int g = 0; g < gridTotal; ++g)
            {
                if (candPxArr[g] >= 0 && candMod2[g] < minMod2AtRefEnd)
                {
                    minMod2AtRefEnd = candMod2[g];
                    nextCandPx = candPxArr[g];
                    nextCandPy = candPyArr[g];
                }
            }

            if (nextCandPx < 0)
            {
                break;
            }

            const double candOffsetX = (static_cast<double>(nextCandPx) - ctx.centerPosX) * ctx.stepX;
            const double candOffsetY = (ctx.centerPosY - static_cast<double>(nextCandPy)) * ctx.stepY;
            const BigFloat candCx = *ctx.centerX + BigFloat(candOffsetX);
            const BigFloat candCy = *ctx.centerY + BigFloat(candOffsetY);
            BigFloat candEndZx(0.0);
            BigFloat candEndZy(0.0);
            bool candEscaped = false;

            const int candLen = StepBigFloatOrbit(
                ctx.type,
                ctx.hasDualMemory,
                candCx,
                candCy,
                0,
                initTargetMaxIter,
                candEndZx,
                candEndZy,
                candidateOrbit,
                candEscaped,
                freshLimbs,
                cancelToken);

            if (cancelToken && cancelToken->load(std::memory_order_relaxed))
            {
                m_hasCachedOrbit = false;
                return false;
            }

            if (candLen > ioCandidate.orbitLen)
            {
                m_hasCachedOrbit = false;
                m_cachedOrbit.swap(candidateOrbit);
                ++m_cachedOrbitVersion;
                ioCandidate.orbitLen = candLen;
                ioCandidate.refPosX = static_cast<double>(nextCandPx);
                ioCandidate.refPosY = static_cast<double>(nextCandPy);
                ioCandidate.refCx = candCx;
                ioCandidate.refCy = candCy;
                ioCandidate.endZx = candEndZx;
                ioCandidate.endZy = candEndZy;
                ioCandidate.escaped = candEscaped;
                ioCandidate.computedMaxIter = initTargetMaxIter;
                ioCandidate.activeLimbs = freshLimbs;
            }
            else
            {
                break;
            }
        }

        // Only record searchZoom when the 8x8 search exhausted the neighborhood without
        // reaching maxIter; overshoot escapes (>= maxIter) must still allow a fresh
        // 8x8 search if a later frame raises maxIter above bestOrbitLen.
        ioCandidate.searchZoom = (ioCandidate.escaped && ioCandidate.orbitLen < ctx.maxIter) ? ctx.clampedZoom : 0.0;
        return true;
    }

    bool DeepReferenceCache::EnsureBlaTable(
        const EnsureContext& ctx,
        ExecutionMode executionMode,
        double refPosX,
        double refPosY,
        int bestRefLen,
        const std::atomic<bool>* cancelToken)
    {
        if (executionMode == ExecutionMode::Automatic && ctx.supportsBla)
        {
            // Include the quarter-pixel halo used by optional subpixel refinement.
            const double maxCx = std::max(std::abs(-.25 - refPosX), std::abs(ctx.width - .75 - refPosX)) * ctx.stepX;
            const double maxCy = std::max(std::abs(refPosY + .25), std::abs(refPosY - (ctx.height - .75))) * ctx.stepY;
            const double cMax = std::hypot(maxCx, maxCy);
            if (m_cachedBlaVersion != m_cachedOrbitVersion ||
                m_cachedBlaRefLen != bestRefLen ||
                cMax > m_cachedBlaCMax * (1.0 + 1e-12) ||
                cMax < m_cachedBlaCMax * 0.25)
            {
                m_cachedBlaVersion = 0;
                m_cachedBlaRefLen = 0;
                m_cachedBlaCMax = 0.0;
                m_cachedMandelbrotBla.Build(m_cachedOrbit.data(), bestRefLen, cMax, cancelToken);
                if (cancelToken && cancelToken->load(std::memory_order_relaxed)) return false;
                m_cachedBlaVersion = m_cachedOrbitVersion;
                m_cachedBlaRefLen = bestRefLen;
                m_cachedBlaCMax = cMax;
            }
        }
        else
        {
            m_cachedMandelbrotBla = {};
            m_cachedBlaVersion = 0;
            m_cachedBlaRefLen = 0;
            m_cachedBlaCMax = 0.0;
        }
        return true;
    }

    bool DeepReferenceCache::Ensure(
        const FractalConfig& config,
        const BigFloat& centerX,
        const BigFloat& centerY,
        ExecutionMode executionMode,
        DeepReferenceState& outState,
        const std::atomic<bool>* cancelToken)
    {
        if (config.width <= 0 || config.height <= 0 || config.maxIterations < 0)
        {
            return false;
        }

        const auto& desc = GetFractalDescriptor(config.fractalType);
        const auto vt = ViewportTransform::FromRenderConfig(config);

        EnsureContext ctx{};
        ctx.type = config.fractalType;
        ctx.hasDualMemory = desc.hasDualMemory;
        ctx.supportsBla = desc.supportsBla;
        ctx.width = config.width;
        ctx.height = config.height;
        ctx.maxIter = config.maxIterations;
        ctx.clampedZoom = vt.zoom;
        ctx.spanX = vt.spanX;
        ctx.spanY = vt.spanY;
        ctx.stepX = vt.step;
        ctx.stepY = vt.step;
        ctx.centerPosX = (static_cast<double>(ctx.width) - 1.0) * 0.5;
        ctx.centerPosY = (static_cast<double>(ctx.height) - 1.0) * 0.5;
        const int rawLimbs = static_cast<int>(std::ceil((std::log2(std::max(1.0, ctx.clampedZoom)) + 96.0) / 32.0));
        ctx.activeLimbs = std::clamp(std::max((rawLimbs + 1) & ~1, m_minActiveLimbs), 4, BigFloat::N);
        // Include full-frame horizontal/vertical span and 8x8 search candidate margin (+/- 0.4375 * span)
        // so reference orbits prepared for a full frame/keyframe are reused across all bands and side strips.
        ctx.samePreparedGrid =
            (m_preparedStepX > 0.0 && std::abs(ctx.stepX - m_preparedStepX) <= m_preparedStepX * 1e-4);
        ctx.maxReuseDiffX = ctx.samePreparedGrid ? std::max(ctx.spanX * 0.48, m_preparedSpanX) : (ctx.spanX * 0.48);
        ctx.maxReuseDiffY = ctx.samePreparedGrid
            ? std::max({ ctx.spanY * 0.96, ctx.spanX * 0.96, m_preparedSpanY })
            : (std::max(ctx.spanY * 2.0, ctx.spanX * 2.0) * 0.48);
        ctx.centerX = &centerX;
        ctx.centerY = &centerY;

        double refPosX = ctx.centerPosX;
        double refPosY = ctx.centerPosY;
        int bestRefLen = 0;

        bool canceled = false;
        const bool reusedCache = TryReuseOrExtendOrbit(ctx, refPosX, refPosY, bestRefLen, cancelToken, canceled);
        if (canceled)
        {
            return false;
        }

        if (!reusedCache)
        {
            const bool hasZoomHint = (m_minActiveLimbs > 0 || m_hasPreferredAnchor);
            const int initTargetMaxIter = (hasZoomHint && ctx.maxIter >= 64)
                ? ExtendIterationTarget(ctx.maxIter)
                : ctx.maxIter;
            const int freshLimbs = (m_hasPreferredAnchor && m_minActiveLimbs == 0)
                ? std::clamp(ctx.activeLimbs + 2, 4, BigFloat::N)
                : ctx.activeLimbs;

            CandidateOrbitState candidate{};
            if (!ComputeInitialReferenceOrbit(ctx, initTargetMaxIter, freshLimbs, candidate, cancelToken))
            {
                return false;
            }
            if (!SearchBestCandidate8x8(ctx, initTargetMaxIter, freshLimbs, candidate, cancelToken))
            {
                return false;
            }

            m_hasCachedOrbit = true;
            m_cachedType = ctx.type;
            m_cachedRefX = candidate.refCx;
            m_cachedRefY = candidate.refCy;
            m_cachedEndZx = candidate.endZx;
            m_cachedEndZy = candidate.endZy;
            m_cachedActiveLimbs = candidate.activeLimbs;
            m_cachedRefLen = candidate.orbitLen;
            m_cachedMaxIter = candidate.computedMaxIter;
            m_cachedSearchZoom = candidate.searchZoom;
            m_cachedEscaped = candidate.escaped;

            refPosX = candidate.refPosX;
            refPosY = candidate.refPosY;
            bestRefLen = ComputeEffectiveRefLen(ctx.maxIter, m_cachedRefLen, m_cachedEscaped);
        }

        if (!EnsureBlaTable(ctx, executionMode, refPosX, refPosY, bestRefLen, cancelToken))
        {
            return false;
        }

        outState.refPosX = refPosX;
        outState.refPosY = refPosY;
        outState.refLen = bestRefLen;
        outState.refCxDouble = m_cachedRefX.ToDouble();
        outState.refCyDouble = m_cachedRefY.ToDouble();
        outState.orbitVersion = m_cachedOrbitVersion;
        outState.orbit = m_cachedOrbit.data();
        outState.mandelbrotBla = &m_cachedMandelbrotBla;
        return true;
    }
}
