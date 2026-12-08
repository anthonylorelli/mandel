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
    inline constexpr double kDemBailoutRadius2 = 65536.0; // R = 256 for < 0.4% asymptotic DEM error, safe in float32

    inline double EffectiveBailoutRadius2(ColoringMode mode) noexcept
    {
        if (mode == ColoringMode::StripeAverage) return kStripeBailoutRadius2;
        if (mode == ColoringMode::DistanceEstimate) return kDemBailoutRadius2;
        return 16.0;
    }

    inline double Softplus(double u) noexcept
    {
        if (!std::isfinite(u)) return (u > 0.0) ? 20.0 : 0.0;
        if (u > 20.0) return u;
        if (u < -20.0) return 0.0;
        return std::log(1.0 + std::exp(u));
    }

    inline bool UsesRealJacobianForDem(FractalType type) noexcept
    {
        switch (type)
        {
        case FractalType::BurningShip:
        case FractalType::Tricorn:
        case FractalType::Celtic:
        case FractalType::Buffalo:
            return true;
        default:
            return false;
        }
    }

    // Encodes a smooth palette phase s >= 0 (before frequency/phaseOffset) into the
    // iteration buffer domain by inverting ColorTheme::MapIterationToPhase(v, 1.0f)
    // = kPhaseLogScale * log(1 + kPhaseInvKnee * v).
    inline float EncodeTrapPotential(double smoothPhase) noexcept
    {
        const double clamped = std::clamp(smoothPhase, 0.0, 12.0);
        return static_cast<float>(static_cast<double>(kPhaseKnee) *
            (std::exp(clamped * static_cast<double>(kPhaseInvLogScale)) - 1.0));
    }

    // Overflow-free analytic complex derivative (holomorphic / Phoenix) and exact 2x2 real Jacobian
    // (Burning Ship / Tricorn / Celtic / Buffalo) tracker with dynamic power-of-2 exponent rescaling.
    struct DemDerivativeTracker
    {
        bool isJulia{ false };
        // Holomorphic / Phoenix complex derivative (scaled by 2^-dzExp)
        double dzr{ 0.0 };
        double dzi{ 0.0 };
        double prevDzr{ 0.0 };
        double prevDzi{ 0.0 };
        // Non-holomorphic 2x2 real Jacobian [[jxx, jxy], [jyx, jyy]] (scaled by 2^-dzExp)
        double jxx{ 0.0 };
        double jxy{ 0.0 };
        double jyx{ 0.0 };
        double jyy{ 0.0 };
        int dzExp{ 0 };

        void Reset(FractalType type, bool julia) noexcept
        {
            isJulia = julia;
            dzExp = 0;
            prevDzr = 0.0;
            prevDzi = 0.0;
            if (julia || type == FractalType::Phoenix)
            {
                dzr = 1.0;
                dzi = 0.0;
                jxx = 1.0;
                jxy = 0.0;
                jyx = 0.0;
                jyy = 1.0;
            }
            else
            {
                dzr = 0.0;
                dzi = 0.0;
                jxx = 0.0;
                jxy = 0.0;
                jyx = 0.0;
                jyy = 0.0;
            }
        }

        void RescaleComplex(bool hasPrev) noexcept
        {
            double peak = std::max(std::abs(dzr), std::abs(dzi));
            if (hasPrev)
            {
                peak = std::max(peak, std::max(std::abs(prevDzr), std::abs(prevDzi)));
            }
            if (peak > 1e100)
            {
                constexpr double kDown = 8.636168555094444625386e-78; // 2^-256
                dzr *= kDown;
                dzi *= kDown;
                if (hasPrev)
                {
                    prevDzr *= kDown;
                    prevDzi *= kDown;
                }
                dzExp += 256;
            }
            else if ((isJulia || dzExp >= 256) && dzExp > -1000000 && peak > 0.0 && peak < 1e-100)
            {
                constexpr double kUp = 1.1579208923731619542357e+77; // 2^+256
                dzr *= kUp;
                dzi *= kUp;
                if (hasPrev)
                {
                    prevDzr *= kUp;
                    prevDzi *= kUp;
                }
                dzExp -= 256;
            }
        }

        void RescaleJacobian() noexcept
        {
            const double peak = std::max(
                std::max(std::abs(jxx), std::abs(jxy)),
                std::max(std::abs(jyx), std::abs(jyy)));
            if (peak > 1e100)
            {
                constexpr double kDown = 8.636168555094444625386e-78; // 2^-256
                jxx *= kDown;
                jxy *= kDown;
                jyx *= kDown;
                jyy *= kDown;
                dzExp += 256;
            }
            else if ((isJulia || dzExp >= 256) && dzExp > -1000000 && peak > 0.0 && peak < 1e-100)
            {
                constexpr double kUp = 1.1579208923731619542357e+77; // 2^+256
                jxx *= kUp;
                jxy *= kUp;
                jyx *= kUp;
                jyy *= kUp;
                dzExp -= 256;
            }
        }

        void Step(FractalType type, double zr, double zi) noexcept
        {
            if (UsesRealJacobianForDem(type))
            {
                double a = 2.0 * zr;
                double b = -2.0 * zi;
                double c = 0.0;
                double d = 0.0;
                switch (type)
                {
                case FractalType::BurningShip:
                {
                    const double sxy = (zr * zi >= 0.0) ? 1.0 : -1.0;
                    c = -2.0 * sxy * zi;
                    d = -2.0 * sxy * zr;
                    break;
                }
                case FractalType::Tricorn:
                    c = -2.0 * zi;
                    d = -2.0 * zr;
                    break;
                case FractalType::Celtic:
                {
                    const double sr = (zr * zr - zi * zi >= 0.0) ? 1.0 : -1.0;
                    a *= sr;
                    b *= sr;
                    c = 2.0 * zi;
                    d = 2.0 * zr;
                    break;
                }
                case FractalType::Buffalo:
                {
                    const double sr = (zr * zr - zi * zi >= 0.0) ? 1.0 : -1.0;
                    const double sxy = (zr * zi >= 0.0) ? 1.0 : -1.0;
                    a *= sr;
                    b *= sr;
                    c = -2.0 * sxy * zi;
                    d = -2.0 * sxy * zr;
                    break;
                }
                default:
                    break;
                }

                double nxx = a * jxx + b * jyx;
                double nxy = a * jxy + b * jyy;
                double nyx = c * jxx + d * jyx;
                double nyy = c * jxy + d * jyy;
                if (!isJulia)
                {
                    if (dzExp == 0)
                    {
                        nxx += 1.0;
                        nyy += 1.0;
                    }
                    else if (nxx == 0.0 && nxy == 0.0 && nyx == 0.0 && nyy == 0.0)
                    {
                        nxx = 1.0;
                        nyy = 1.0;
                        dzExp = 0;
                    }
                    else if (dzExp <= 1022)
                    {
                        const double invScale = std::ldexp(1.0, -dzExp);
                        nxx += invScale;
                        nyy += invScale;
                    }
                }
                jxx = nxx;
                jxy = nxy;
                jyx = nyx;
                jyy = nyy;
                RescaleJacobian();
                return;
            }

            if (type == FractalType::Phoenix)
            {
                const double nextDzr = 2.0 * (zr * dzr - zi * dzi) - 0.5 * prevDzr;
                const double nextDzi = 2.0 * (zr * dzi + zi * dzr) - 0.5 * prevDzi;
                prevDzr = dzr;
                prevDzi = dzi;
                dzr = nextDzr;
                dzi = nextDzi;
                RescaleComplex(true);
                return;
            }

            double nextDzr = 0.0;
            double nextDzi = 0.0;
            if (type == FractalType::CubicMultibrot)
            {
                const double z2r = 3.0 * (zr * zr - zi * zi);
                const double z2i = 6.0 * zr * zi;
                nextDzr = z2r * dzr - z2i * dzi;
                nextDzi = z2r * dzi + z2i * dzr;
            }
            else
            {
                nextDzr = 2.0 * (zr * dzr - zi * dzi);
                nextDzi = 2.0 * (zr * dzi + zi * dzr);
            }

            if (!isJulia)
            {
                if (dzExp == 0)
                {
                    nextDzr += 1.0;
                }
                else if (nextDzr == 0.0 && nextDzi == 0.0)
                {
                    nextDzr = 1.0;
                    dzExp = 0;
                }
                else if (dzExp <= 1022)
                {
                    nextDzr += std::ldexp(1.0, -dzExp);
                }
            }
            dzr = nextDzr;
            dzi = nextDzi;
            RescaleComplex(false);
        }

        double ComputeLogDerivNorm(FractalType type) const noexcept
        {
            constexpr double kLn2 = 0.69314718055994530942;
            if (UsesRealJacobianForDem(type))
            {
                const double frob2 = 0.5 * (jxx * jxx + jxy * jxy + jyx * jyx + jyy * jyy);
                if (!std::isfinite(frob2) || !(frob2 > 0.0)) return -1e30;
                return 0.5 * std::log(frob2) + static_cast<double>(dzExp) * kLn2;
            }
            const double dz2 = dzr * dzr + dzi * dzi;
            if (!std::isfinite(dz2) || !(dz2 > 0.0)) return -1e30;
            return 0.5 * std::log(dz2) + static_cast<double>(dzExp) * kLn2;
        }

        float FinishDem(FractalType type, double escZr, double escZi, double logDemRefStep) const noexcept
        {
            constexpr double kLn2 = 0.69314718055994530942;
            constexpr double kLn8 = 2.07944154167983592825;
            const double mod2 = escZr * escZr + escZi * escZi;
            if (!std::isfinite(mod2) || mod2 <= 1.0) return EncodeTrapPotential(12.0);
            const double logAbsZ = 0.5 * std::log(mod2);
            if (!std::isfinite(logAbsZ) || !(logAbsZ > 0.0)) return EncodeTrapPotential(12.0);
            const double logLogAbsZ = std::log(logAbsZ);

            double logD = 0.0;
            if (UsesRealJacobianForDem(type))
            {
                const double gx = jxx * escZr + jyx * escZi;
                const double gy = jxy * escZr + jyy * escZi;
                const double grad2 = gx * gx + gy * gy;
                const double frob2 = 0.5 * (jxx * jxx + jxy * jxy + jyx * jyx + jyy * jyy);
                // Guard against momentary fold-crease zeros using 0.25 * ||J||_F * |z|.
                const double effGrad2 = std::max(grad2, 0.0625 * frob2 * mod2);
                if (!std::isfinite(effGrad2) || !(effGrad2 > 0.0)) return EncodeTrapPotential(12.0);
                const double logGrad = 0.5 * std::log(effGrad2) + static_cast<double>(dzExp) * kLn2;
                logD = 2.0 * logAbsZ + logLogAbsZ - logGrad;
            }
            else
            {
                const double dz2 = dzr * dzr + dzi * dzi;
                if (!std::isfinite(dz2) || !(dz2 > 0.0)) return EncodeTrapPotential(12.0);
                const double logDz = 0.5 * std::log(dz2) + static_cast<double>(dzExp) * kLn2;
                logD = logAbsZ + logLogAbsZ - logDz;
            }

            if (!std::isfinite(logD)) return EncodeTrapPotential(12.0);
            const double u = kLn8 - (logD - logDemRefStep);
            const double smoothPhase = 0.85 * Softplus(u);
            return EncodeTrapPotential(smoothPhase);
        }
    };

    // Orthogonal interior shading accumulator (Atom-Domain / Min-|z| / Conformal Interior Distance).
    struct InteriorColorAccumulator
    {
        InteriorColoringMode mode{ InteriorColoringMode::Solid };
        double minMod2{ 1e300 };
        int atomPeriod{ 0 };
        double superConvPhase{ -1.0 };

        void Sample(int iter, double mod2) noexcept
        {
            if (mode == InteriorColoringMode::Solid) return;
            if (std::isfinite(mod2) && mod2 < minMod2)
            {
                // Lock atomPeriod once the orbit enters a superattracting neighborhood (|z| < 1e-5)
                // so float32 vs float64 underflow steps never shift superattracting periods (e.g. Basilica c=-1).
                if (minMod2 > 1e-10)
                {
                    atomPeriod = iter;
                }
                minMod2 = mod2;
            }
            if (mode == InteriorColoringMode::InteriorDistance &&
                superConvPhase < 0.0 &&
                std::isfinite(mod2) && mod2 < 1e-8)
            {
                constexpr double kInvLn2 = 1.44269504088896340736;
                constexpr double kLogEps = -9.210340371976184; // log(1e-4)
                const double dist = std::max(std::sqrt(std::max(mod2, 0.0)), 1e-30);
                const double ratio = std::log(dist) / kLogEps;
                const double frac = (ratio > 1.0) ? (std::log(ratio) * kInvLn2) : 0.0;
                superConvPhase = std::max(0.0, static_cast<double>(iter) - frac);
            }
        }

        float FinishAtomDomain() const noexcept
        {
            const int p = std::max(1, atomPeriod);
            const double smoothPhase = 1.2 * std::log(1.0 + static_cast<double>(p));
            return EncodeInteriorPotential(smoothPhase);
        }

        float FinishMinOrbit() const noexcept
        {
            if (!(minMod2 < 1e290)) return EncodeInteriorPotential(0.0);
            const double d = std::max(std::sqrt(std::max(minMod2, 0.0)), 1e-30);
            const double smoothPhase = 0.65 * Softplus(-std::log(d));
            return EncodeInteriorPotential(smoothPhase);
        }

        static float FinishInteriorDistanceFromLogMult(double logMult) noexcept
        {
            if (!std::isfinite(logMult)) return EncodeInteriorPotential(0.0);
            const double clampedLog = std::clamp(logMult, -70.0, 0.0);
            const double mu = std::clamp(std::exp(clampedLog), 0.0, 1.0 - 1e-4);
            const double smoothPhase = 0.9 * std::log(1.0 + 1.0 / (1.0 - mu));
            return EncodeInteriorPotential(smoothPhase);
        }

        float FinishJuliaInteriorDistance(
            int iter,
            int cyclePeriod,
            double logMult,
            double logDz) const noexcept
        {
            if (superConvPhase >= 0.0 && (!std::isfinite(logMult) || logMult < -15.0))
            {
                return EncodeInteriorPotential(0.55 * superConvPhase);
            }
            const int p = std::max(1, cyclePeriod);
            const double logMuPerStep = (std::isfinite(logMult) && logMult < -1e-4)
                ? (logMult / static_cast<double>(p))
                : 0.0;
            const double logPhiDeriv = (logMuPerStep < 0.0)
                ? (logDz - static_cast<double>(iter) * logMuPerStep)
                : logDz;
            if (!std::isfinite(logPhiDeriv)) return EncodeInteriorPotential(0.0);
            const double smoothPhase = 0.65 * Softplus(logPhiDeriv + 1.5);
            return EncodeInteriorPotential(smoothPhase);
        }
    };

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
            case ColoringMode::DistanceEstimate:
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

    // Finds the smallest primitive cycle period k in [1, 64] from a settled interior orbit state
    // (tolerance |z_{n+k} - z_n|^2 < 1e-8), avoiding float32/double rounding-loop multiples of p.
    inline int DetectStandardPrimitivePeriod(
        FractalType type,
        double zr,
        double zi,
        double prevZr,
        double prevZi,
        double cx,
        double cy,
        int fallbackPeriod) noexcept
    {
        const int safeFallback = std::clamp(fallbackPeriod, 1, 512);
        double tzr = zr;
        double tzi = zi;
        double tPrevZr = prevZr;
        double tPrevZi = prevZi;
        double bestD2 = 1e30;
        int bestK = safeFallback;
        for (int k = 1; k <= 64; ++k)
        {
            const double zr2 = tzr * tzr;
            const double zi2 = tzi * tzi;
            switch (type)
            {
            case FractalType::Mandelbrot:
                tzi = 2.0 * tzr * tzi + cy;
                tzr = zr2 - zi2 + cx;
                break;
            case FractalType::BurningShip:
                tzi = -2.0 * std::abs(tzr * tzi) + cy;
                tzr = zr2 - zi2 + cx;
                break;
            case FractalType::Tricorn:
                tzi = -2.0 * tzr * tzi + cy;
                tzr = zr2 - zi2 + cx;
                break;
            case FractalType::Celtic:
                tzi = 2.0 * tzr * tzi + cy;
                tzr = std::abs(zr2 - zi2) + cx;
                break;
            case FractalType::Buffalo:
                tzi = -2.0 * std::abs(tzr * tzi) + cy;
                tzr = std::abs(zr2 - zi2) + cx;
                break;
            case FractalType::CubicMultibrot:
            {
                const double nextZr = tzr * (zr2 - 3.0 * zi2) + cx;
                tzi = tzi * (3.0 * zr2 - zi2) + cy;
                tzr = nextZr;
                break;
            }
            case FractalType::Phoenix:
            {
                const double nextZr = zr2 - zi2 + 0.5667 - 0.5 * tPrevZr;
                const double nextZi = 2.0 * tzr * tzi - 0.5 * tPrevZi;
                tPrevZr = tzr;
                tPrevZi = tzi;
                tzr = nextZr;
                tzi = nextZi;
                break;
            }
            default:
                return safeFallback;
            }
            const double dr = tzr - zr;
            const double di = tzi - zi;
            double d2 = dr * dr + di * di;
            if (type == FractalType::Phoenix)
            {
                const double pdr = tPrevZr - prevZr;
                const double pdi = tPrevZi - prevZi;
                d2 += pdr * pdr + pdi * pdi;
            }
            if (!std::isfinite(d2)) return safeFallback;
            if (d2 < 1e-8) return k;
            if (d2 < bestD2)
            {
                bestD2 = d2;
                bestK = k;
            }
        }
        return (bestD2 < 1e-4) ? bestK : safeFallback;
    }

    // Computes ln|mu| for an attracting cycle of length `period` starting at current (zr, zi)
    // (and (prevZr, prevZi) for Phoenix). Used by InteriorColoringMode::InteriorDistance.
    inline double ComputeStandardCycleLogMultiplier(
        FractalType type,
        double zr,
        double zi,
        double prevZr,
        double prevZi,
        double cx,
        double cy,
        int period) noexcept
    {
        const int p = std::clamp(period, 1, 512);
        if (type == FractalType::Phoenix)
        {
            double ur = 1.0, ui = 0.0, pur = 0.0, pui = 0.0;
            const int warmup = std::clamp(p, 8, 32);
            double logMult = 0.0;
            for (int step = 0; step < warmup + p; ++step)
            {
                const double nUr = 2.0 * (zr * ur - zi * ui) - 0.5 * pur;
                const double nUi = 2.0 * (zr * ui + zi * ur) - 0.5 * pui;
                const double norm2 = nUr * nUr + nUi * nUi + ur * ur + ui * ui;
                const double invNorm = (std::isfinite(norm2) && norm2 > 1e-60) ? (1.0 / std::sqrt(norm2)) : 0.0;
                if (step >= warmup)
                {
                    logMult += 0.5 * std::log(std::max(norm2, 1e-60));
                }
                pur = ur * invNorm;
                pui = ui * invNorm;
                ur = nUr * invNorm;
                ui = nUi * invNorm;

                const double nextZr = zr * zr - zi * zi + 0.5667 - 0.5 * prevZr;
                const double nextZi = 2.0 * zr * zi - 0.5 * prevZi;
                prevZr = zr;
                prevZi = zi;
                zr = nextZr;
                zi = nextZi;
            }
            return logMult;
        }

        double logMult = 0.0;
        for (int step = 0; step < p; ++step)
        {
            const double zr2 = zr * zr;
            const double zi2 = zi * zi;
            const double mod2 = zr2 + zi2;
            if (!std::isfinite(mod2)) return 0.0;
            if (type == FractalType::CubicMultibrot)
            {
                logMult += std::log(std::max(3.0 * mod2, 1e-60));
                const double nextZr = zr * (zr2 - 3.0 * zi2) + cx;
                zi = zi * (3.0 * zr2 - zi2) + cy;
                zr = nextZr;
            }
            else
            {
                logMult += 0.5 * std::log(std::max(4.0 * mod2, 1e-60));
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
                default:
                    break;
                }
            }
        }
        return logMult;
    }

    inline float EvalStandardPoint(
        FractalType type,
        double cx,
        double cy,
        int maxIter,
        bool smooth,
        ColoringMode coloringMode = ColoringMode::EscapeTime,
        InteriorColoringMode interiorMode = InteriorColoringMode::Solid,
        double logDemRefStep = -5.832854534045353) noexcept
    {
        const auto& desc = GetFractalDescriptor(type);
        const bool useOrbitColor = (coloringMode != ColoringMode::EscapeTime && desc.supportsOrbitColoring);
        const bool useDem = (coloringMode == ColoringMode::DistanceEstimate && desc.supportsOrbitColoring);
        const InteriorColoringMode effInteriorMode = desc.supportsOrbitColoring
            ? interiorMode
            : InteriorColoringMode::Solid;
        const bool useInteriorColor = (effInteriorMode != InteriorColoringMode::Solid);
        const double bailoutRadius2 = desc.supportsOrbitColoring
            ? EffectiveBailoutRadius2(coloringMode)
            : 16.0;
        constexpr double invLn2 = 1.44269504088896340736; // 1.0 / ln(2)

        // Fast check for points in cardioid or main bulb (Mandelbrot with Solid interior only)
        if (type == FractalType::Mandelbrot && !useInteriorColor && IsInMandelbrotCardioidOrBulb(cx, cy))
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
        int detectedPeriod = 0;
        bool trapped = false;
        int iter = 0;
        OrbitColorAccumulator orbitColor{ coloringMode };
        InteriorColorAccumulator interiorAcc{ effInteriorMode };
        DemDerivativeTracker dem{};
        if (useDem)
        {
            dem.Reset(type, false);
        }

        auto runEscapeLoop = [&](auto&& stepFn) noexcept
        {
            while (iter < maxIter && (zr2 + zi2) <= bailoutRadius2)
            {
                if (useDem)
                {
                    dem.Step(type, zr, zi);
                }
                stepFn();
                zr2 = zr * zr;
                zi2 = zi * zi;
                iter++;
                const double mod2 = zr2 + zi2;
                if (useOrbitColor && !useDem)
                {
                    orbitColor.Sample(zr, zi, mod2);
                }
                if (useInteriorColor)
                {
                    interiorAcc.Sample(iter, mod2);
                }
                if (zr == checkZr && zi == checkZi)
                {
                    detectedPeriod = stepsSinceCheck + 1;
                    trapped = true;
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
                if (useDem)
                {
                    dem.Step(FractalType::Phoenix, zr, zi);
                }
                const double nextZr = zr2 - zi2 + 0.5667 - 0.5 * prevZr;
                const double nextZi = 2.0 * zr * zi - 0.5 * prevZi;
                prevZr = zr;
                prevZi = zi;
                zr = nextZr;
                zi = nextZi;
                zr2 = zr * zr;
                zi2 = zi * zi;
                iter++;
                const double mod2 = zr2 + zi2;
                if (useOrbitColor && !useDem)
                {
                    orbitColor.Sample(zr, zi, mod2);
                }
                if (useInteriorColor)
                {
                    interiorAcc.Sample(iter, mod2);
                }
                if (zr == checkZr && zi == checkZi && prevZr == checkPrevZr && prevZi == checkPrevZi)
                {
                    detectedPeriod = stepsSinceCheck + 1;
                    trapped = true;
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

        if (trapped || iter >= maxIter)
        {
            if (!useInteriorColor) return -1.0f;
            switch (effInteriorMode)
            {
            case InteriorColoringMode::AtomDomain:
                return interiorAcc.FinishAtomDomain();
            case InteriorColoringMode::MinOrbit:
                return interiorAcc.FinishMinOrbit();
            case InteriorColoringMode::InteriorDistance:
            {
                const int fallbackP = (detectedPeriod > 0)
                    ? std::min(detectedPeriod, 512)
                    : std::clamp(interiorAcc.atomPeriod, 1, 256);
                const int p = DetectStandardPrimitivePeriod(
                    type, zr, zi, prevZr, prevZi, cx, cy, fallbackP);
                const double logMult = ComputeStandardCycleLogMultiplier(
                    type, zr, zi, prevZr, prevZi, cx, cy, p);
                return InteriorColorAccumulator::FinishInteriorDistanceFromLogMult(logMult);
            }
            case InteriorColoringMode::Solid:
            default:
                return -1.0f;
            }
        }

        if (useDem)
        {
            return dem.FinishDem(type, zr, zi, logDemRefStep);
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
