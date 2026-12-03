#pragma once
#include "FractalConfig.h"
#include "PaletteSettings.h"
#include <algorithm>
#include <cmath>

namespace Mandelbrot::detail
{
    // Computes |A + a| - |A| without catastrophic cancellation when |a| << |A|
    inline double DiffAbs(double A, double a) noexcept
    {
        const double sum = A + a;
        if ((A >= 0.0 && sum >= 0.0) || (A < 0.0 && sum < 0.0))
        {
            return A >= 0.0 ? a : -a;
        }
        return std::abs(sum) - std::abs(A);
    }

    // Checks |Z + dz|^2 < |dz|^2 without squaring underflow when |dz| < 1e-150.
    inline bool ShouldRebaseScaled(double rx, double ry, double dx, double dy) noexcept
    {
        const double maxD = std::max(std::abs(dx), std::abs(dy));
        if (!(maxD > 0.0)) return false;
        if (maxD >= 1e-150)
        {
            const double zx = rx + dx;
            const double zy = ry + dy;
            return (zx * zx + zy * zy) < (dx * dx + dy * dy);
        }
        if (std::max(std::abs(rx), std::abs(ry)) >= 3.0 * maxD)
        {
            return false;
        }
        int e = 0;
        (void)std::frexp(maxD, &e);
        const double szx = std::ldexp(rx, -e) + std::ldexp(dx, -e);
        const double szy = std::ldexp(ry, -e) + std::ldexp(dy, -e);
        const double sdx = std::ldexp(dx, -e);
        const double sdy = std::ldexp(dy, -e);
        return (szx * szx + szy * szy) < (sdx * sdx + sdy * sdy);
    }

    // Analytic interior check for the quadratic Mandelbrot set cardioid and period-2 bulb
    inline bool IsInMandelbrotCardioidOrBulb(double x, double y) noexcept
    {
        // Main Cardioid test
        const double x_minus_quarter = x - 0.25;
        const double y2 = y * y;
        const double q = x_minus_quarter * x_minus_quarter + y2;
        if (q * (q + x_minus_quarter) <= 0.25 * y2) return true;

        // Period-2 bulb test: (x + 1)^2 + y^2 <= 1/16 (0.0625)
        const double x_plus_1 = x + 1.0;
        if (x_plus_1 * x_plus_1 + y2 <= 0.0625) return true;

        return false;
    }

    // Advances up to 3 post-bailout iterations and computes continuous normalized iteration count
    inline float ComputeSmoothEscapeIteration(
        FractalType type,
        int iter,
        double zr,
        double zi,
        double prevZr,
        double prevZi,
        double cx,
        double cy,
        double invLn2) noexcept
    {
        (void)invLn2;
        double zr2 = zr * zr;
        double zi2 = zi * zi;
        int smoothIter = iter;
        const auto& desc = GetFractalDescriptor(type);
        const double maxExtraMod2 = (desc.degree >= 3.0) ? 1e60 : 1e100;

        for (int extra = 0; extra < 3 && (zr2 + zi2) < maxExtraMod2; ++extra)
        {
            switch (type)
            {
            case FractalType::Mandelbrot:
                zi = 2.0 * zr * zi + cy;
                zr = zr2 - zi2 + cx;
                break;
            case FractalType::BurningShip:
                zi = -2.0 * std::abs(zr * zi) + cy;
                zr = zr2 - zi2 + cx;
                break;
            case FractalType::Tricorn:
                zi = -2.0 * zr * zi + cy;
                zr = zr2 - zi2 + cx;
                break;
            case FractalType::Celtic:
                zi = 2.0 * zr * zi + cy;
                zr = std::abs(zr2 - zi2) + cx;
                break;
            case FractalType::Buffalo:
                zi = -2.0 * std::abs(zr * zi) + cy;
                zr = std::abs(zr2 - zi2) + cx;
                break;
            case FractalType::CubicMultibrot:
            {
                const double nextZr = zr * (zr2 - 3.0 * zi2) + cx;
                zi = zi * (3.0 * zr2 - zi2) + cy;
                zr = nextZr;
                break;
            }
            case FractalType::Phoenix:
            {
                const double nextZr = zr2 - zi2 + 0.5667 - 0.5 * prevZr;
                const double nextZi = 2.0 * zr * zi - 0.5 * prevZi;
                prevZr = zr;
                prevZi = zi;
                zr = nextZr;
                zi = nextZi;
                break;
            }
            case FractalType::Newton:
                break;
            }
            zr2 = zr * zr;
            zi2 = zi * zi;
            smoothIter++;
        }

        const double invLnDegree = desc.invLnDegree;
        const double mod2 = zr2 + zi2;
        if (!std::isfinite(mod2)) return static_cast<float>(iter);
        if (mod2 <= 1.0) return 0.0f;
        const double logZn = std::log(mod2) * 0.5;
        const double nu = smoothIter + 1.0 - std::log(logZn) * invLnDegree;
        return static_cast<float>(nu > 0.0 ? nu : 0.0);
    }

    // Advances one hardware-double perturbation step relative to reference state (rx, ry)
    inline void StepPerturbationDelta(
        FractalType type,
        double rx,
        double ry,
        double zx,
        double zy,
        double dcx,
        double dcy,
        double& dx,
        double& dy,
        double& prevDx,
        double& prevDy) noexcept
    {
        const double sx = rx + zx;
        const double sy = ry + zy;
        switch (type)
        {
        case FractalType::Mandelbrot:
        {
            const double nextDx = sx * dx - sy * dy + dcx;
            const double nextDy = sx * dy + sy * dx + dcy;
            dx = nextDx;
            dy = nextDy;
            break;
        }
        case FractalType::BurningShip:
        {
            const double daX = DiffAbs(rx, dx);
            const double daY = DiffAbs(ry, dy);
            const double nextDx = sx * dx - sy * dy + dcx;
            const double nextDy = -2.0 * (std::abs(rx) * daY + std::abs(ry) * daX + daX * daY) + dcy;
            dx = nextDx;
            dy = nextDy;
            break;
        }
        case FractalType::Tricorn:
        {
            const double nextDx = sx * dx - sy * dy + dcx;
            const double nextDy = -(sx * dy + sy * dx) + dcy;
            dx = nextDx;
            dy = nextDy;
            break;
        }
        case FractalType::Celtic:
        {
            const double nextDx = DiffAbs(rx * rx - ry * ry, sx * dx - sy * dy) + dcx;
            const double nextDy = sx * dy + sy * dx + dcy;
            dx = nextDx;
            dy = nextDy;
            break;
        }
        case FractalType::Buffalo:
        {
            const double daX = DiffAbs(rx, dx);
            const double daY = DiffAbs(ry, dy);
            const double nextDx = DiffAbs(rx * rx - ry * ry, sx * dx - sy * dy) + dcx;
            const double nextDy = -2.0 * (std::abs(rx) * daY + std::abs(ry) * daX + daX * daY) + dcy;
            dx = nextDx;
            dy = nextDy;
            break;
        }
        case FractalType::CubicMultibrot:
        {
            const double pxTerm = (rx * rx - ry * ry) + (rx * zx - ry * zy) + (zx * zx - zy * zy);
            const double pyTerm = 2.0 * rx * ry + (rx * zy + ry * zx) + 2.0 * zx * zy;
            const double nextDx = pxTerm * dx - pyTerm * dy + dcx;
            const double nextDy = pxTerm * dy + pyTerm * dx + dcy;
            dx = nextDx;
            dy = nextDy;
            break;
        }
        case FractalType::Phoenix:
        {
            const double nextDx = sx * dx - sy * dy - 0.5 * prevDx;
            const double nextDy = sx * dy + sy * dx - 0.5 * prevDy;
            prevDx = dx;
            prevDy = dy;
            dx = nextDx;
            dy = nextDy;
            break;
        }
        case FractalType::Newton:
            break;
        }
    }

    inline constexpr double kStripeBailoutRadius2 = 1e6; // R = 1000 for seamless Harkonen stripe blending

    // Encodes a smooth palette phase s >= 0 (before frequency/phaseOffset) into the
    // iteration buffer domain by inverting ColorTheme::MapIterationToPhase(v, 1.0f)
    // = kPhaseLogScale * log(1 + kPhaseInvKnee * v).
    inline float EncodeTrapPotential(double smoothPhase) noexcept
    {
        const double clamped = std::clamp(smoothPhase, 0.0, 12.0);
        return static_cast<float>(static_cast<double>(kPhaseKnee) *
            (std::exp(clamped * static_cast<double>(kPhaseInvLogScale)) - 1.0));
    }

    struct OrbitColorAccumulator
    {
        ColoringMode mode{ ColoringMode::EscapeTime };
        double stripeSum{ 0.0 };
        double prevStripeSum{ 0.0 };
        int stripeCount{ 0 };
        double minDist{ 1e30 };

        void Sample(double zr, double zi, double mod2) noexcept
        {
            switch (mode)
            {
            case ColoringMode::StripeAverage:
            {
                prevStripeSum = stripeSum;
                const double angle = (zr == 0.0 && zi == 0.0) ? 0.0 : std::atan2(zi, zr);
                stripeSum += 0.5 + 0.5 * std::sin(3.0 * angle);
                ++stripeCount;
                break;
            }
            case ColoringMode::OrbitTrapPoint:
                minDist = std::min(minDist, mod2); // tracks min |z|^2; sqrt applied in Finish()
                break;
            case ColoringMode::OrbitTrapCross:
                minDist = std::min(minDist, std::min(std::abs(zr), std::abs(zi)));
                break;
            case ColoringMode::OrbitTrapRing:
                minDist = std::min(minDist, std::abs(std::sqrt(std::max(mod2, 0.0)) - 1.0));
                break;
            case ColoringMode::EscapeTime:
            default:
                break;
            }
        }

        float Finish(FractalType type, int iter, double escapeMod2, double bailout2, bool smooth) const noexcept
        {
            if (mode == ColoringMode::StripeAverage)
            {
                if (stripeCount <= 0) return 0.0f;
                const double curAvg = stripeSum / static_cast<double>(stripeCount);
                double avg = curAvg;
                double t = 1.0;
                if (smooth && stripeCount >= 2 && std::isfinite(escapeMod2) && escapeMod2 > 1.0 && bailout2 > 1.0)
                {
                    const double logZn = 0.5 * std::log(escapeMod2);
                    const double logR = 0.5 * std::log(bailout2);
                    if (logZn > 0.0 && logR > 0.0)
                    {
                        const double invLnDeg = GetFractalDescriptor(type).invLnDegree;
                        t = std::clamp(1.0 - std::log(logZn / logR) * invLnDeg, 0.0, 1.0);
                        const double prevAvg = prevStripeSum / static_cast<double>(stripeCount - 1);
                        avg = prevAvg * (1.0 - t) + curAvg * t;
                    }
                }
                const double contIter = std::max(0.0, static_cast<double>(iter - 1) + t);
                const double smoothPhase = avg * 2.4 + 0.18 * std::log(1.0 + static_cast<double>(kPhaseInvKnee) * contIter);
                return EncodeTrapPotential(smoothPhase);
            }

            if (minDist >= 1e29) return 0.0f;
            const double d = (mode == ColoringMode::OrbitTrapPoint)
                ? std::sqrt(std::max(minDist, 0.0))
                : minDist;
            const double smoothPhase = 0.9 * std::log(1.0 + 1.0 / std::max(d, 1e-4));
            return EncodeTrapPotential(smoothPhase);
        }
    };

    inline float EvalStandardPoint(
        FractalType type,
        double cx,
        double cy,
        int maxIter,
        bool smooth,
        ColoringMode coloringMode = ColoringMode::EscapeTime) noexcept
    {
        const auto& desc = GetFractalDescriptor(type);
        const bool useOrbitColor = (coloringMode != ColoringMode::EscapeTime && desc.supportsOrbitColoring);
        const double bailoutRadius2 = (useOrbitColor && coloringMode == ColoringMode::StripeAverage)
            ? kStripeBailoutRadius2
            : 16.0; // R=4, R^2=16 for smooth coloring
        constexpr double invLn2 = 1.44269504088896340736; // 1.0 / ln(2)

        // Fast check for points in cardioid or main bulb (Mandelbrot only)
        if (type == FractalType::Mandelbrot && IsInMandelbrotCardioidOrBulb(cx, cy))
        {
            return -1.0f; // Inside set
        }

        if (desc.isNewtonBasin)
        {
            double zr = cx;
            double zi = cy;
            int iter = 0;
            int rootIndex = -1;
            double distSq = 0.0;

            constexpr double ROOT1_Y = 0.86602540378443864676;
            constexpr double TOLERANCE_SQ = 1e-8;

            while (iter < maxIter)
            {
                const double scale = std::max(std::abs(zr), std::abs(zi));
                if (!(scale > 1e-150) || !std::isfinite(scale))
                {
                    break;
                }

                // Check distance squared to Root 0: (1, 0)
                const double d0 = (zr - 1.0) * (zr - 1.0) + zi * zi;
                if (d0 < TOLERANCE_SQ)
                {
                    rootIndex = 0;
                    distSq = d0;
                    break;
                }

                // Check distance squared to Root 1: (-0.5, +ROOT1_Y)
                const double d1 = (zr + 0.5) * (zr + 0.5) + (zi - ROOT1_Y) * (zi - ROOT1_Y);
                if (d1 < TOLERANCE_SQ)
                {
                    rootIndex = 1;
                    distSq = d1;
                    break;
                }

                // Check distance squared to Root 2: (-0.5, -ROOT1_Y)
                const double d2 = (zr + 0.5) * (zr + 0.5) + (zi + ROOT1_Y) * (zi + ROOT1_Y);
                if (d2 < TOLERANCE_SQ)
                {
                    rootIndex = 2;
                    distSq = d2;
                    break;
                }

                // Normalize by max(|zr|, |zi|) so 1/(3*z^2) never suffers r^4 underflow or overflow.
                const double invS = 1.0 / scale;
                const double ur = zr * invS;
                const double ui = zi * invS;
                const double u2 = ur * ur + ui * ui;
                const double invU2 = 1.0 / u2;
                const double invU4 = invU2 * invU2;
                const double invS2 = invS * invS;
                const double nextZr = (2.0 / 3.0) * zr + (1.0 / 3.0) * ((ur * ur - ui * ui) * invU4) * invS2;
                const double nextZi = (2.0 / 3.0) * zi - (1.0 / 3.0) * ((2.0 * ur * ui) * invU4) * invS2;

                zr = nextZr;
                zi = nextZi;
                iter++;
            }

            if (rootIndex < 0 || iter >= maxIter)
            {
                return -1.0f; // Did not converge
            }

            float smoothVal = static_cast<float>(iter);
            if (smooth)
            {
                const double dist = std::max(std::sqrt(distSq), 1e-12);
                constexpr double logEps = -9.210340371976184; // log(1e-4)
                const double ratio = std::log(dist) / logEps;
                if (ratio > 1.0)
                {
                    const double frac = std::log(ratio) * invLn2;
                    smoothVal = static_cast<float>(std::max(0.0, iter - frac));
                }
            }
            return EncodeNewtonIteration(rootIndex, smoothVal);
        }

        double zr = 0.0;
        double zi = 0.0;
        double zr2 = 0.0;
        double zi2 = 0.0;
        double prevZr = 0.0;
        double prevZi = 0.0;
        double checkZr = 0.0;
        double checkZi = 0.0;
        double checkPrevZr = 0.0;
        double checkPrevZi = 0.0;
        int checkPeriod = 8;
        int stepsSinceCheck = 0;
        int iter = 0;
        OrbitColorAccumulator orbitColor{ coloringMode };

        auto runEscapeLoop = [&](auto&& stepFn) noexcept
        {
            while (iter < maxIter && (zr2 + zi2) <= bailoutRadius2)
            {
                stepFn();
                zr2 = zr * zr;
                zi2 = zi * zi;
                iter++;
                if (useOrbitColor)
                {
                    orbitColor.Sample(zr, zi, zr2 + zi2);
                }
                if (zr == checkZr && zi == checkZi)
                {
                    iter = maxIter;
                    break;
                }
                if (++stepsSinceCheck == checkPeriod)
                {
                    checkZr = zr;
                    checkZi = zi;
                    stepsSinceCheck = 0;
                    if (checkPeriod < 1024) checkPeriod <<= 1;
                }
            }
        };

        switch (type)
        {
        case FractalType::Mandelbrot:
            runEscapeLoop([&]() noexcept {
                zi = 2.0 * zr * zi + cy;
                zr = zr2 - zi2 + cx;
            });
            break;

        case FractalType::BurningShip:
            runEscapeLoop([&]() noexcept {
                zi = -2.0 * std::abs(zr * zi) + cy;
                zr = zr2 - zi2 + cx;
            });
            break;

        case FractalType::Tricorn:
            runEscapeLoop([&]() noexcept {
                zi = -2.0 * zr * zi + cy;
                zr = zr2 - zi2 + cx;
            });
            break;

        case FractalType::Celtic:
            runEscapeLoop([&]() noexcept {
                zi = 2.0 * zr * zi + cy;
                zr = std::abs(zr2 - zi2) + cx;
            });
            break;

        case FractalType::Buffalo:
            runEscapeLoop([&]() noexcept {
                zi = -2.0 * std::abs(zr * zi) + cy;
                zr = std::abs(zr2 - zi2) + cx;
            });
            break;

        case FractalType::CubicMultibrot:
            runEscapeLoop([&]() noexcept {
                const double nextZr = zr * (zr2 - 3.0 * zi2) + cx;
                zi = zi * (3.0 * zr2 - zi2) + cy;
                zr = nextZr;
            });
            break;

        case FractalType::Phoenix:
            zr = cy;
            zi = cx;
            zr2 = zr * zr;
            zi2 = zi * zi;
            while (iter < maxIter && (zr2 + zi2) <= bailoutRadius2)
            {
                const double nextZr = zr2 - zi2 + 0.5667 - 0.5 * prevZr;
                const double nextZi = 2.0 * zr * zi - 0.5 * prevZi;
                prevZr = zr;
                prevZi = zi;
                zr = nextZr;
                zi = nextZi;
                zr2 = zr * zr;
                zi2 = zi * zi;
                iter++;
                if (useOrbitColor)
                {
                    orbitColor.Sample(zr, zi, zr2 + zi2);
                }
                if (zr == checkZr && zi == checkZi && prevZr == checkPrevZr && prevZi == checkPrevZi)
                {
                    iter = maxIter;
                    break;
                }
                if (++stepsSinceCheck == checkPeriod)
                {
                    checkZr = zr;
                    checkZi = zi;
                    checkPrevZr = prevZr;
                    checkPrevZi = prevZi;
                    stepsSinceCheck = 0;
                    if (checkPeriod < 1024) checkPeriod <<= 1;
                }
            }
            break;

        case FractalType::Newton:
            break;
        }

        if (iter >= maxIter)
        {
            return -1.0f; // Inside set
        }

        if (useOrbitColor)
        {
            return orbitColor.Finish(type, iter, zr2 + zi2, bailoutRadius2, smooth);
        }

        if (smooth)
        {
            return ComputeSmoothEscapeIteration(type, iter, zr, zi, prevZr, prevZi, cx, cy, invLn2);
        }

        return static_cast<float>(iter);
    }
}
