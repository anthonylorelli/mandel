#include "DeepZoomSolver.h"
#include "FractalFormulas.h"
#include "JuliaSolver.h"
#include "MandelbrotBla.h"
#include "RenderPass.h"
#include "ViewportTransform.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>

namespace Mandelbrot
{
    namespace
    {
        // Extended-exponent complex number: (mx + i*my) * 2^e, with max(|mx|, |my|) in [0.5, 1.0) or both 0 with e = 0.
        // Used when Newton orbits or ultra-deep perturbation deltas (zoom near 1e300) exceed IEEE-754 double exponent range.
        constexpr int kCpuExpOverflow = 1073741824;
        constexpr int kCpuExpOverflowGuard = 1000000000;

        struct CpuComplexExp
        {
            double mx{ 0.0 };
            double my{ 0.0 };
            int e{ 0 };
        };

        inline bool IsZeroExp(const CpuComplexExp& v) noexcept
        {
            return v.mx == 0.0 && v.my == 0.0;
        }

        inline void RenormExp(CpuComplexExp& v) noexcept
        {
            if (!std::isfinite(v.mx) || !std::isfinite(v.my))
            {
                v.mx = 1.0;
                v.my = 0.0;
                v.e = kCpuExpOverflow;
                return;
            }
            const double peak = std::max(std::abs(v.mx), std::abs(v.my));
            if (peak == 0.0)
            {
                v.mx = 0.0;
                v.my = 0.0;
                v.e = 0;
                return;
            }
            int de = 0;
            (void)std::frexp(peak, &de);
            v.mx = std::ldexp(v.mx, -de);
            v.my = std::ldexp(v.my, -de);
            const int64_t ne = static_cast<int64_t>(v.e) + static_cast<int64_t>(de);
            if (ne >= kCpuExpOverflowGuard)
            {
                v.mx = 1.0;
                v.my = 0.0;
                v.e = kCpuExpOverflow;
            }
            else if (ne <= -kCpuExpOverflowGuard)
            {
                v.mx = 0.0;
                v.my = 0.0;
                v.e = 0;
            }
            else
            {
                v.e = static_cast<int>(ne);
            }
        }

        inline CpuComplexExp MakeComplexExp(double x, double y, int exp2 = 0) noexcept
        {
            CpuComplexExp r{ x, y, exp2 };
            RenormExp(r);
            return r;
        }

        inline CpuComplexExp FromBigFloatExp(const BigFloat& bx, const BigFloat& by) noexcept
        {
            double mx = 0.0;
            double my = 0.0;
            int64_t ex = 0;
            int64_t ey = 0;
            bx.ToFrexp(mx, ex);
            by.ToFrexp(my, ey);
            if (mx == 0.0 && my == 0.0) return {};
            if (mx == 0.0)
            {
                return MakeComplexExp(0.0, my, static_cast<int>(std::clamp<int64_t>(ey, -kCpuExpOverflow, kCpuExpOverflow)));
            }
            if (my == 0.0)
            {
                return MakeComplexExp(mx, 0.0, static_cast<int>(std::clamp<int64_t>(ex, -kCpuExpOverflow, kCpuExpOverflow)));
            }
            const int64_t eMax = std::max(ex, ey);
            const double sx = (eMax - ex > 100) ? 0.0 : std::ldexp(mx, static_cast<int>(ex - eMax));
            const double sy = (eMax - ey > 100) ? 0.0 : std::ldexp(my, static_cast<int>(ey - eMax));
            return MakeComplexExp(sx, sy, static_cast<int>(std::clamp<int64_t>(eMax, -kCpuExpOverflow, kCpuExpOverflow)));
        }

        inline CpuComplexExp AddExp(const CpuComplexExp& a, const CpuComplexExp& b) noexcept
        {
            if (IsZeroExp(a)) return b;
            if (IsZeroExp(b)) return a;
            if (a.e >= kCpuExpOverflowGuard || b.e >= kCpuExpOverflowGuard) return { 1.0, 0.0, kCpuExpOverflow };
            const int64_t diff = static_cast<int64_t>(a.e) - static_cast<int64_t>(b.e);
            if (diff >= 0)
            {
                if (diff > 100) return a;
                const double s = std::ldexp(1.0, -static_cast<int>(diff));
                return MakeComplexExp(a.mx + b.mx * s, a.my + b.my * s, a.e);
            }
            if (-diff > 100) return b;
            const double s = std::ldexp(1.0, static_cast<int>(diff));
            return MakeComplexExp(a.mx * s + b.mx, a.my * s + b.my, b.e);
        }

        inline CpuComplexExp SubExp(const CpuComplexExp& a, const CpuComplexExp& b) noexcept
        {
            return AddExp(a, { -b.mx, -b.my, b.e });
        }

        inline CpuComplexExp ScaleExp(const CpuComplexExp& a, double s) noexcept
        {
            if (IsZeroExp(a) || s == 0.0) return {};
            if (a.e >= kCpuExpOverflowGuard) return { 1.0, 0.0, kCpuExpOverflow };
            return MakeComplexExp(a.mx * s, a.my * s, a.e);
        }

        inline CpuComplexExp MulExp(const CpuComplexExp& a, const CpuComplexExp& b) noexcept
        {
            if (IsZeroExp(a) || IsZeroExp(b)) return {};
            if (a.e >= kCpuExpOverflowGuard || b.e >= kCpuExpOverflowGuard) return { 1.0, 0.0, kCpuExpOverflow };
            const int64_t ne = static_cast<int64_t>(a.e) + static_cast<int64_t>(b.e);
            if (ne >= kCpuExpOverflowGuard) return { 1.0, 0.0, kCpuExpOverflow };
            if (ne <= -kCpuExpOverflowGuard) return {};
            return MakeComplexExp(
                a.mx * b.mx - a.my * b.my,
                a.mx * b.my + a.my * b.mx,
                static_cast<int>(ne));
        }

        inline CpuComplexExp DivExp(const CpuComplexExp& a, const CpuComplexExp& b) noexcept
        {
            if (IsZeroExp(b)) return { 1.0, 0.0, kCpuExpOverflow };
            if (IsZeroExp(a)) return {};
            if (a.e >= kCpuExpOverflowGuard) return { 1.0, 0.0, kCpuExpOverflow };
            if (b.e >= kCpuExpOverflowGuard) return {};
            const double bm2 = b.mx * b.mx + b.my * b.my;
            const double invBm2 = 1.0 / bm2;
            const int64_t ne = static_cast<int64_t>(a.e) - static_cast<int64_t>(b.e);
            if (ne >= kCpuExpOverflowGuard) return { 1.0, 0.0, kCpuExpOverflow };
            if (ne <= -kCpuExpOverflowGuard) return {};
            return MakeComplexExp(
                (a.mx * b.mx + a.my * b.my) * invBm2,
                (a.my * b.mx - a.mx * b.my) * invBm2,
                static_cast<int>(ne));
        }

        inline bool Mod2LessExp(const CpuComplexExp& a, const CpuComplexExp& b) noexcept
        {
            if (IsZeroExp(b)) return false;
            if (IsZeroExp(a)) return true;
            const int64_t diff = static_cast<int64_t>(a.e) - static_cast<int64_t>(b.e);
            if (diff <= -2) return true;
            if (diff >= 2) return false;
            const double am2 = a.mx * a.mx + a.my * a.my;
            const double bm2 = b.mx * b.mx + b.my * b.my;
            if (diff == -1) return am2 < 4.0 * bm2;
            if (diff == 1) return 4.0 * am2 < bm2;
            return am2 < bm2;
        }

        inline void ToDoubleExp(const CpuComplexExp& a, double& outX, double& outY) noexcept
        {
            if (IsZeroExp(a) || a.e < -1075)
            {
                outX = 0.0;
                outY = 0.0;
                return;
            }
            if (a.e > 1020)
            {
                outX = std::copysign(std::numeric_limits<double>::infinity(), a.mx);
                outY = std::copysign(std::numeric_limits<double>::infinity(), a.my);
                return;
            }
            outX = std::ldexp(a.mx, a.e);
            outY = std::ldexp(a.my, a.e);
        }

        inline bool ExceedsBailoutExp(
            const CpuComplexExp& z,
            double bailoutRadius2,
            double& outZx,
            double& outZy) noexcept
        {
            if (IsZeroExp(z)) return false;
            if (z.e > 500)
            {
                ToDoubleExp(z, outZx, outZy);
                return true;
            }
            if (z.e < -50) return false;
            const double zx = std::ldexp(z.mx, z.e);
            const double zy = std::ldexp(z.my, z.e);
            const double mod2 = zx * zx + zy * zy;
            if (!std::isfinite(mod2) || mod2 > bailoutRadius2)
            {
                outZx = zx;
                outZy = zy;
                return true;
            }
            return false;
        }

        // Computes |A + a| - |A| where A is an O(1) double and a = aMant * 2^aExp, returning (outMant, outExp).
        inline void DiffAbsRealExp(double A, double aMant, int aExp, double& outMant, int& outExp) noexcept
        {
            if (aMant == 0.0 || !std::isfinite(aMant))
            {
                outMant = 0.0;
                outExp = 0;
                return;
            }
            int de = 0;
            aMant = std::frexp(aMant, &de);
            const int64_t aE = static_cast<int64_t>(aExp) + static_cast<int64_t>(de);
            if (A == 0.0)
            {
                outMant = std::abs(aMant);
                outExp = static_cast<int>(std::clamp<int64_t>(aE, -kCpuExpOverflow, kCpuExpOverflow));
                return;
            }
            int eA = 0;
            const double mA = std::frexp(A, &eA);
            const int64_t diff = aE - static_cast<int64_t>(eA);
            if (diff <= -2)
            {
                // |a| < 0.5 * |A| guarantees A and A + a share the same sign.
                outMant = (A >= 0.0) ? aMant : -aMant;
                outExp = static_cast<int>(std::clamp<int64_t>(aE, -kCpuExpOverflow, kCpuExpOverflow));
                return;
            }
            if (diff > 60)
            {
                outMant = std::abs(aMant);
                outExp = static_cast<int>(std::clamp<int64_t>(aE, -kCpuExpOverflow, kCpuExpOverflow));
                return;
            }
            const int eMax = std::max(eA, static_cast<int>(aE));
            const double sA = std::ldexp(mA, eA - eMax);
            const double sa = std::ldexp(aMant, static_cast<int>(aE) - eMax);
            const double val = detail::DiffAbs(sA, sa);
            if (val == 0.0)
            {
                outMant = 0.0;
                outExp = 0;
                return;
            }
            outMant = std::frexp(val, &de);
            outExp = eMax + de;
        }

        inline CpuComplexExp CombineRealExp(double mx, int ex, double my, int ey) noexcept
        {
            if (mx == 0.0 && my == 0.0) return {};
            if (mx == 0.0) return MakeComplexExp(0.0, my, ey);
            if (my == 0.0) return MakeComplexExp(mx, 0.0, ex);
            const int64_t eMax = std::max(static_cast<int64_t>(ex), static_cast<int64_t>(ey));
            const double sx = (eMax - ex > 100) ? 0.0 : std::ldexp(mx, static_cast<int>(ex - eMax));
            const double sy = (eMax - ey > 100) ? 0.0 : std::ldexp(my, static_cast<int>(ey - eMax));
            return MakeComplexExp(sx, sy, static_cast<int>(std::clamp<int64_t>(eMax, -kCpuExpOverflow, kCpuExpOverflow)));
        }

        double ComputeNewtonDeepZoom(
            const FractalConfig& config,
            const BigFloat& centerX,
            const BigFloat& centerY,
            int activeLimbs,
            double spanX,
            double stepX,
            double stepY,
            double invLn2,
            std::chrono::high_resolution_clock::time_point startTime,
            std::vector<float>& sampleWeights,
            std::vector<float>& outIterations,
            const std::atomic<bool>* cancelToken,
            std::vector<SubpixelSamples>* subpixelSamples)
        {
            const int width = config.width;
            const int height = config.height;
            const int maxIter = config.maxIterations;
            const bool smooth = config.smooth;

            int spanExp = 0;
            const double spanXMant = std::frexp(spanX, &spanExp);
            const double aspect = static_cast<double>(height) / static_cast<double>(width);
            const double stepXMant = spanXMant / static_cast<double>(width);
            const double stepYMant = (spanXMant * aspect) / static_cast<double>(height);

            // Reference pixel for Newton's Fractal: avoid exact origin singularity if center is within 0.5*span of (0, 0).
            // Compare in extended-exponent space so spanX^2 never underflows at extreme zooms.
            int refPx = width / 2;
            int refPy = height / 2;
            const CpuComplexExp centerExp = FromBigFloatExp(centerX, centerY);
            const CpuComplexExp halfSpanExp = MakeComplexExp(0.5 * spanXMant, 0.0, spanExp);
            if (Mod2LessExp(centerExp, halfSpanExp))
            {
                refPx = width / 3;
                refPy = height / 3;
            }

            auto makeRefCoord = [&](int px, int py, BigFloat& outX, BigFloat& outY) noexcept
            {
                const double refOffXMant = ((static_cast<double>(px) + 0.5) - 0.5 * static_cast<double>(width)) * stepXMant;
                const double refOffYMant = (0.5 * static_cast<double>(height) - (static_cast<double>(py) + 0.5)) * stepYMant;
                outX = centerX + BigFloat::FromMantExp(refOffXMant, spanExp);
                outY = centerY + BigFloat::FromMantExp(refOffYMant, spanExp);
            };

            BigFloat cRefX;
            BigFloat cRefY;
            makeRefCoord(refPx, refPy, cRefX, cRefY);
            if (cRefX.IsZero() && cRefY.IsZero())
            {
                refPx = (refPx + 1 < width) ? (refPx + 1) : std::max(0, refPx - 1);
                refPy = (refPy + 1 < height) ? (refPy + 1) : std::max(0, refPy - 1);
                makeRefCoord(refPx, refPy, cRefX, cRefY);
            }

            std::vector<double> refX(static_cast<size_t>(maxIter) + 1);
            std::vector<double> refY(static_cast<size_t>(maxIter) + 1);
            std::vector<CpuComplexExp> refExp(static_cast<size_t>(maxIter) + 1);
            int refLen = 0;
            bool refNeedsExp = (stepX < 1e-140 || stepY < 1e-140 || spanX < 1e-130);

            BigFloat Zx = cRefX;
            BigFloat Zy = cRefY;
            const BigFloat oneThird = BigFloat(1.0) / BigFloat(3.0);
            const BigFloat twoThirds = BigFloat(2.0) / BigFloat(3.0);

            for (int m = 0; m <= maxIter; ++m)
            {
                if (cancelToken && cancelToken->load(std::memory_order_relaxed))
                {
                    return 0.0;
                }

                const CpuComplexExp zExp = FromBigFloatExp(Zx, Zy);
                refExp[m] = zExp;
                double rx = 0.0;
                double ry = 0.0;
                ToDoubleExp(zExp, rx, ry);
                refX[m] = rx;
                refY[m] = ry;
                const double peakRef = std::max(std::abs(rx), std::abs(ry));
                if (!std::isfinite(peakRef) || (peakRef > 0.0 && (peakRef < 1e-120 || peakRef > 1e120)))
                {
                    refNeedsExp = true;
                }
                refLen = m;

                if (m == maxIter) break;

                const BigFloat Zx2 = Zx.Sqr(activeLimbs);
                const BigFloat Zy2 = Zy.Sqr(activeLimbs);
                const BigFloat R2 = Zx2 + Zy2;
                if (R2.IsZero()) break;

                const BigFloat R4 = R2.Sqr(activeLimbs);
                if (R4.IsZero()) break;
                const BigFloat invR4 = R4.Reciprocal();

                const BigFloat Zxy = Zx.Mul(Zy, activeLimbs);
                const BigFloat twoZxy = Zxy + Zxy;

                const BigFloat nextZx = Zx.Mul(twoThirds, activeLimbs) + (Zx2 - Zy2).Mul(invR4, activeLimbs).Mul(oneThird, activeLimbs);
                const BigFloat nextZy = Zy.Mul(twoThirds, activeLimbs) - twoZxy.Mul(invR4, activeLimbs).Mul(oneThird, activeLimbs);
                Zx = nextZx;
                Zy = nextZy;
            }

            constexpr double ROOT1_Y = 0.86602540378443864676;
            constexpr double TOLERANCE_SQ = 1e-8;
            constexpr CpuComplexExp kOneExp{ 0.5, 0.0, 1 };

            auto finishNewton = [&](int rootIndex, int iter, double distSq) noexcept -> float
            {
                if (rootIndex < 0 || iter >= maxIter)
                {
                    return -1.0f;
                }
                float smoothVal = static_cast<float>(iter);
                if (smooth)
                {
                    const double dist = std::max(std::sqrt(distSq), 1e-12);
                    constexpr double logEps = -9.210340371976184;
                    const double ratio = std::log(dist) / logEps;
                    if (ratio > 1.0)
                    {
                        const double frac = std::log(ratio) * invLn2;
                        smoothVal = static_cast<float>(std::max(0.0, iter - frac));
                    }
                }
                return EncodeNewtonIteration(rootIndex, smoothVal);
            };

            auto checkRoots = [&](double zr, double zi, int& rootIndex, double& distSq) noexcept -> bool
            {
                const double d0 = (zr - 1.0) * (zr - 1.0) + zi * zi;
                if (d0 < TOLERANCE_SQ)
                {
                    rootIndex = 0;
                    distSq = d0;
                    return true;
                }
                const double d1 = (zr + 0.5) * (zr + 0.5) + (zi - ROOT1_Y) * (zi - ROOT1_Y);
                if (d1 < TOLERANCE_SQ)
                {
                    rootIndex = 1;
                    distSq = d1;
                    return true;
                }
                const double d2 = (zr + 0.5) * (zr + 0.5) + (zi + ROOT1_Y) * (zi + ROOT1_Y);
                if (d2 < TOLERANCE_SQ)
                {
                    rootIndex = 2;
                    distSq = d2;
                    return true;
                }
                return false;
            };

            auto evalNewtonPixelExp = [&](double px, double py) noexcept -> float
            {
                CpuComplexExp d = MakeComplexExp(
                    (px - static_cast<double>(refPx)) * stepXMant,
                    (static_cast<double>(refPy) - py) * stepYMant,
                    spanExp);
                CpuComplexExp z{};
                int m = 0;
                bool inPerturbation = (refLen > 0);
                if (!inPerturbation)
                {
                    z = AddExp(refExp[0], d);
                }

                int iter = 0;
                int rootIndex = -1;
                double distSq = 0.0;

                while (iter < maxIter)
                {
                    if (inPerturbation)
                    {
                        const CpuComplexExp refZ = refExp[m];
                        z = AddExp(refZ, d);
                        if (IsZeroExp(z) || z.e < -500000000 || z.e >= kCpuExpOverflowGuard)
                        {
                            break;
                        }
                        if (z.e >= -2 && z.e <= 2)
                        {
                            const double zr = std::ldexp(z.mx, z.e);
                            const double zi = std::ldexp(z.my, z.e);
                            if (checkRoots(zr, zi, rootIndex, distSq)) break;
                        }
                        if (m >= refLen || IsZeroExp(refZ) || !Mod2LessExp(d, ScaleExp(refZ, 1e-3)))
                        {
                            inPerturbation = false;
                            continue;
                        }

                        const CpuComplexExp sumZ = AddExp(refZ, z);
                        const CpuComplexExp num = MulExp(d, sumZ);
                        const CpuComplexExp p = MulExp(refZ, z);
                        const CpuComplexExp q = MulExp(p, p);
                        const CpuComplexExp frac = ScaleExp(DivExp(num, q), 1.0 / 3.0);
                        d = SubExp(ScaleExp(d, 2.0 / 3.0), frac);
                        ++m;
                        ++iter;
                    }
                    else
                    {
                        if (IsZeroExp(z) || z.e < -500000000 || z.e >= kCpuExpOverflowGuard)
                        {
                            break;
                        }
                        if (z.e >= -2 && z.e <= 2)
                        {
                            const double zr = std::ldexp(z.mx, z.e);
                            const double zi = std::ldexp(z.my, z.e);
                            if (checkRoots(zr, zi, rootIndex, distSq)) break;
                        }
                        const CpuComplexExp z2 = MulExp(z, z);
                        const CpuComplexExp invZ2 = DivExp(kOneExp, z2);
                        z = AddExp(ScaleExp(z, 2.0 / 3.0), ScaleExp(invZ2, 1.0 / 3.0));
                        ++iter;
                    }
                }

                return finishNewton(rootIndex, iter, distSq);
            };

            auto evalNewtonPixel = [&](double px, double py) -> float
            {
                if (cancelToken && cancelToken->load(std::memory_order_relaxed)) return -1.0f;
                if (refNeedsExp)
                {
                    return evalNewtonPixelExp(px, py);
                }

                const double dcy = static_cast<double>(refPy - py) * stepY;
                const double dcx = static_cast<double>(px - refPx) * stepX;

                double dx = dcx;
                double dy = dcy;
                double zr = 0.0;
                double zi = 0.0;
                int m = 0;
                bool inPerturbation = (refLen > 0);

                if (!inPerturbation)
                {
                    zr = refX[0] + dx;
                    zi = refY[0] + dy;
                }

                int iter = 0;
                int rootIndex = -1;
                double distSq = 0.0;

                while (iter < maxIter)
                {
                    if (inPerturbation)
                    {
                        const double rx = refX[m];
                        const double ry = refY[m];
                        zr = rx + dx;
                        zi = ry + dy;

                        const double sR = std::max(std::abs(rx), std::abs(ry));
                        const double sZ = std::max(std::abs(zr), std::abs(zi));
                        if (!(sZ > 1e-135) || sZ > 1e135 || !std::isfinite(sZ))
                        {
                            return evalNewtonPixelExp(px, py);
                        }

                        if (checkRoots(zr, zi, rootIndex, distSq)) break;

                        const double maxD = std::max(std::abs(dx), std::abs(dy));
                        if (m >= refLen || !(sR > 1e-135) || sR > 1e135 || maxD >= 1e-3 * sR)
                        {
                            inPerturbation = false;
                            continue;
                        }

                        // Normalize Z by sR and z by sZ so q = (u*v)^2 stays in [1, 16] with zero |Z|^8 underflow/overflow.
                        const double invSR = 1.0 / sR;
                        const double invSZ = 1.0 / sZ;
                        const double ur = rx * invSR;
                        const double ui = ry * invSR;
                        const double vr = zr * invSZ;
                        const double vi = zi * invSZ;
                        const double pr = ur * vr - ui * vi;
                        const double pi = ur * vi + ui * vr;
                        const double qx = pr * pr - pi * pi;
                        const double qy = 2.0 * pr * pi;
                        const double qMod2 = qx * qx + qy * qy;
                        if (!(qMod2 > 0.0) || !std::isfinite(qMod2))
                        {
                            return evalNewtonPixelExp(px, py);
                        }

                        const double dScaledX = dx * invSR;
                        const double dScaledY = dy * invSR;
                        const double sScaledX = (rx + zr) * invSZ;
                        const double sScaledY = (ry + zi) * invSZ;
                        const double numX = dScaledX * sScaledX - dScaledY * sScaledY;
                        const double numY = dScaledX * sScaledY + dScaledY * sScaledX;
                        const double invDenom = (invSR * invSZ) / (3.0 * qMod2);
                        const double fracX = (numX * qx + numY * qy) * invDenom;
                        const double fracY = (numY * qx - numX * qy) * invDenom;
                        if (!std::isfinite(fracX) || !std::isfinite(fracY))
                        {
                            return evalNewtonPixelExp(px, py);
                        }

                        dx = (2.0 / 3.0) * dx - fracX;
                        dy = (2.0 / 3.0) * dy - fracY;
                        m++;
                        iter++;
                    }
                    else
                    {
                        const double scale = std::max(std::abs(zr), std::abs(zi));
                        if (!(scale > 1e-135) || scale > 1e135 || !std::isfinite(scale))
                        {
                            return evalNewtonPixelExp(px, py);
                        }

                        if (checkRoots(zr, zi, rootIndex, distSq)) break;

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
                }

                return finishNewton(rootIndex, iter, distSq);
            };

            detail::ExecuteRenderPass(
                width,
                height,
                config.renderStride,
                config.edgeRefine,
                smooth,
                FractalType::Newton,
                outIterations,
                cancelToken,
                evalNewtonPixel);

            detail::RefineSubpixels(width, height, smooth, FractalType::Newton, outIterations, sampleWeights,
                subpixelSamples, cancelToken, evalNewtonPixel);

            const auto endTime = std::chrono::high_resolution_clock::now();
            const std::chrono::duration<double, std::milli> elapsed = endTime - startTime;
            return elapsed.count();
        }
    }

    double ComputeDeepZoomFrame(
        const FractalConfig& config,
        const BigFloat& centerX,
        const BigFloat& centerY,
        ExecutionMode executionMode,
        DeepReferenceCache& referenceCache,
        std::vector<float>& sampleWeights,
        std::vector<float>& outIterations,
        const std::atomic<bool>* cancelToken,
        std::vector<SubpixelSamples>* subpixelSamples)
    {
        if (subpixelSamples) subpixelSamples->clear();
        if (config.juliaSet)
        {
            auto julia = config;
            julia.SetCenter(centerX, centerY);
            return ComputeJuliaSet(julia, outIterations, sampleWeights, cancelToken, subpixelSamples);
        }
        const auto startTime = std::chrono::high_resolution_clock::now();

        const int width = config.width;
        const int height = config.height;
        const int maxIter = config.maxIterations;
        const bool smooth = config.smooth;
        const FractalType type = config.fractalType;

        if (width <= 0 || height <= 0) return 0.0;

        const size_t totalPixels = static_cast<size_t>(width) * static_cast<size_t>(height);
        if (outIterations.size() != totalPixels)
        {
            outIterations.resize(totalPixels);
        }

        const auto& desc = GetFractalDescriptor(type);
        const double aspect = static_cast<double>(height) / static_cast<double>(width);
        const double clampedZoom = ClampRenderZoom(config.zoom);
        const double spanX = 3.0 / clampedZoom;
        const double spanY = spanX * aspect;
        const double stepX = spanX / static_cast<double>(width);
        const double stepY = spanY / static_cast<double>(height);
        const double invLn2 = 1.0 / std::log(2.0);
        int spanExp = 0;
        const double spanXMant = std::frexp(spanX, &spanExp);
        const double stepXMant = spanXMant / static_cast<double>(width);
        const double stepYMant = (spanXMant * aspect) / static_cast<double>(height);
        const bool useDeepExpCpu = (stepX < 1e-280 || stepY < 1e-280);

        // Adaptive precision limb count: only multiply the limbs required for the current zoom depth
        // plus ~96 guard bits (3 limbs), rounded up to even limb counts and clamped to [4, BigFloat::N].
        const int rawLimbs = static_cast<int>(std::ceil((std::log2(std::max(1.0, clampedZoom)) + 96.0) / 32.0));
        const int activeLimbs = std::clamp((rawLimbs + 1) & ~1, 4, BigFloat::N);

        if (desc.isNewtonBasin)
        {
            return ComputeNewtonDeepZoom(
                config, centerX, centerY, activeLimbs,
                spanX, stepX, stepY, invLn2, startTime,
                sampleWeights, outIterations, cancelToken, subpixelSamples);
        }

        // Escape-time fractals:
        // High-precision reference orbit + hardware double perturbation with Zhuoran's dynamic rebasing,
        // cross-frame reference orbit caching, and fast sample-grid reference search when the center escapes early.
        const ColoringMode coloringMode = config.coloringMode;
        const bool useOrbitColor = (coloringMode != ColoringMode::EscapeTime);
        const bool useDem = (coloringMode == ColoringMode::DistanceEstimate);
        const InteriorColoringMode interiorMode = config.interiorColoringMode;
        const bool useInteriorColor = (interiorMode != InteriorColoringMode::Solid);
        const double logDemRefStep = ComputeDemLogRefStep(config);
        const double bailoutRadius2 = detail::EffectiveBailoutRadius2(coloringMode);
        DeepReferenceState refState{};
        if (!referenceCache.Ensure(config, centerX, centerY, executionMode, refState, cancelToken))
        {
            return 0.0;
        }

        const double refPosX = refState.refPosX;
        const double refPosY = refState.refPosY;
        const int refLen = refState.refLen;
        const ComplexOrbitPoint* orbitPtr = refState.orbit;
        const double refCxDouble = refState.refCxDouble;
        const double refCyDouble = refState.refCyDouble;
        const detail::BlaTable& bla = *refState.mandelbrotBla;

        auto stepDeepExpDelta = [&](int& m, CpuComplexExp& d, const CpuComplexExp& dc,
                                    double& outZx, double& outZy) noexcept
        {
            double rx = orbitPtr[m].x;
            double ry = orbitPtr[m].y;
            CpuComplexExp refZ = MakeComplexExp(rx, ry, 0);
            const CpuComplexExp z = AddExp(refZ, d);
            ToDoubleExp(z, outZx, outZy);

            if (m == refLen || (m > 0 && Mod2LessExp(z, d)))
            {
                d = z;
                m = 0;
                rx = 0.0;
                ry = 0.0;
                refZ = {};
            }

            switch (type)
            {
            case FractalType::Mandelbrot:
                d = AddExp(MulExp(AddExp(refZ, z), d), dc);
                break;
            case FractalType::Tricorn:
            {
                CpuComplexExp prod = MulExp(AddExp(refZ, z), d);
                prod.my = -prod.my;
                d = AddExp(prod, dc);
                break;
            }
            case FractalType::CubicMultibrot:
            {
                const CpuComplexExp quad = AddExp(MulExp(refZ, refZ), AddExp(MulExp(refZ, z), MulExp(z, z)));
                d = AddExp(MulExp(d, quad), dc);
                break;
            }
            case FractalType::BurningShip:
            {
                const CpuComplexExp sumZ = AddExp(refZ, z);
                const double prodX = sumZ.mx * d.mx - sumZ.my * d.my;
                const double prodY = sumZ.mx * d.my + sumZ.my * d.mx;
                const int prodE = sumZ.e + d.e;
                double dyM = 0.0;
                int dyE = 0;
                DiffAbsRealExp(2.0 * rx * ry, prodY, prodE, dyM, dyE);
                d = AddExp(CombineRealExp(prodX, prodE, -dyM, dyE), dc);
                break;
            }
            case FractalType::Celtic:
            {
                const CpuComplexExp sumZ = AddExp(refZ, z);
                const double prodX = sumZ.mx * d.mx - sumZ.my * d.my;
                const double prodY = sumZ.mx * d.my + sumZ.my * d.mx;
                const int prodE = sumZ.e + d.e;
                double dxM = 0.0;
                int dxE = 0;
                DiffAbsRealExp(rx * rx - ry * ry, prodX, prodE, dxM, dxE);
                d = AddExp(CombineRealExp(dxM, dxE, prodY, prodE), dc);
                break;
            }
            case FractalType::Buffalo:
            {
                const CpuComplexExp sumZ = AddExp(refZ, z);
                const double prodX = sumZ.mx * d.mx - sumZ.my * d.my;
                const double prodY = sumZ.mx * d.my + sumZ.my * d.mx;
                const int prodE = sumZ.e + d.e;
                double dxM = 0.0;
                double dyM = 0.0;
                int dxE = 0;
                int dyE = 0;
                DiffAbsRealExp(rx * rx - ry * ry, prodX, prodE, dxM, dxE);
                DiffAbsRealExp(2.0 * rx * ry, prodY, prodE, dyM, dyE);
                d = AddExp(CombineRealExp(dxM, dxE, -dyM, dyE), dc);
                break;
            }
            case FractalType::Phoenix:
            case FractalType::Newton:
                break;
            }
            ++m;
        };

        auto evalDeepPixel = [&](double px, double py) -> float
        {
            if (cancelToken && cancelToken->load(std::memory_order_relaxed)) return -1.0f;
            const double dcy = (refPosY - static_cast<double>(py)) * stepY;
            const double dcx = (static_cast<double>(px) - refPosX) * stepX;
            double dx = 0.0;
            double dy = 0.0;
            double prevDx = 0.0;
            double prevDy = 0.0;
            int m = 0;
            int iter = 0;
            double escapedZx = 0.0;
            double escapedZy = 0.0;
            double escapedPrevZx = 0.0;
            double escapedPrevZy = 0.0;
            detail::OrbitColorAccumulator orbitColor{ coloringMode };
            detail::InteriorColorAccumulator interiorAcc{ interiorMode };
            detail::DemDerivativeTracker dem{};
            if (useDem)
            {
                dem.Reset(type, false);
            }
            double interiorLogMult = 0.0;
            bool hasInteriorLogMult = false;

            if (useDeepExpCpu && !desc.hasDualMemory)
            {
                const CpuComplexExp dc = MakeComplexExp(
                    (static_cast<double>(px) - refPosX) * stepXMant,
                    (refPosY - static_cast<double>(py)) * stepYMant,
                    spanExp);
                CpuComplexExp d{};
                while (iter < maxIter)
                {
                    const double rx = orbitPtr[m].x;
                    const double ry = orbitPtr[m].y;
                    const CpuComplexExp refZ = MakeComplexExp(rx, ry, 0);
                    const CpuComplexExp z = AddExp(refZ, d);

                    double zxD = 0.0;
                    double zyD = 0.0;
                    if (useOrbitColor || useInteriorColor)
                    {
                        ToDoubleExp(z, zxD, zyD);
                        const double mod2D = zxD * zxD + zyD * zyD;
                        if (iter > 0)
                        {
                            if (useOrbitColor && !useDem) orbitColor.Sample(zxD, zyD, mod2D);
                            if (useInteriorColor) interiorAcc.Sample(iter, mod2D);
                        }
                    }

                    if (ExceedsBailoutExp(z, bailoutRadius2, escapedZx, escapedZy))
                    {
                        break;
                    }

                    if (useDem)
                    {
                        dem.Step(type, zxD, zyD);
                    }
                    double unusedX = 0.0, unusedY = 0.0;
                    stepDeepExpDelta(m, d, dc, unusedX, unusedY);
                    ++iter;
                }

                if (iter >= maxIter && useInteriorColor && maxIter > 0 && refLen > 0)
                {
                    const int cm = std::min(m, refLen);
                    double zxD = 0.0, zyD = 0.0;
                    ToDoubleExp(AddExp(MakeComplexExp(orbitPtr[cm].x, orbitPtr[cm].y, 0), d), zxD, zyD);
                    interiorAcc.Sample(maxIter, zxD * zxD + zyD * zyD);
                }

                if (iter >= maxIter && interiorMode == InteriorColoringMode::InteriorDistance && refLen > 0)
                {
                    const int pFallback = std::clamp(interiorAcc.atomPeriod, 1, 256);
                    const int maxSteps = std::max(pFallback, 64);
                    double z0x = 0.0, z0y = 0.0;
                    double runningLogMult = 0.0;
                    double bestD2 = 1e30;
                    double bestLogMult = 0.0;
                    double fallbackLogMult = 0.0;
                    for (int step = 0; step <= maxSteps; ++step)
                    {
                        double zxD = 0.0, zyD = 0.0;
                        stepDeepExpDelta(m, d, dc, zxD, zyD);
                        const double mod2D = zxD * zxD + zyD * zyD;
                        if (!std::isfinite(mod2D))
                        {
                            interiorLogMult = 0.0;
                            break;
                        }
                        if (step == 0)
                        {
                            z0x = zxD;
                            z0y = zyD;
                        }
                        else
                        {
                            const double dzx = zxD - z0x;
                            const double dzy = zyD - z0y;
                            const double d2 = dzx * dzx + dzy * dzy;
                            if (step <= 64)
                            {
                                if (d2 < 1e-8)
                                {
                                    interiorLogMult = runningLogMult;
                                    break;
                                }
                                if (d2 < bestD2)
                                {
                                    bestD2 = d2;
                                    bestLogMult = runningLogMult;
                                }
                            }
                            if (step == pFallback)
                            {
                                fallbackLogMult = runningLogMult;
                            }
                            if (step == 64)
                            {
                                if (bestD2 < 1e-4)
                                {
                                    interiorLogMult = bestLogMult;
                                    break;
                                }
                                if (pFallback <= 64)
                                {
                                    interiorLogMult = fallbackLogMult;
                                    break;
                                }
                            }
                            if (step == maxSteps)
                            {
                                interiorLogMult = runningLogMult;
                                break;
                            }
                        }
                        runningLogMult += (type == FractalType::CubicMultibrot)
                            ? std::log(std::max(3.0 * mod2D, 1e-60))
                            : (0.5 * std::log(std::max(4.0 * mod2D, 1e-60)));
                    }
                    hasInteriorLogMult = true;
                }
            }
            else if (desc.supportsBla && !useOrbitColor && !useInteriorColor)
            {
                auto result = bla.Enabled()
                    ? detail::EvalMandelbrotPerturbation<true>(orbitPtr, refLen, maxIter, dcx, dcy, bla)
                    : detail::EvalMandelbrotPerturbation<false>(orbitPtr, refLen, maxIter, dcx, dcy, bla);
                if (result.replay != detail::ReplayReason::None)
                    result = detail::EvalMandelbrotPerturbation<false>(orbitPtr, refLen, maxIter, dcx, dcy, bla);
                iter = result.iterations;
                escapedZx = result.x;
                escapedZy = result.y;
            }
            else if (desc.hasDualMemory)
            {
                bool inPerturbation = true;
                double zr = 0.0;
                double zi = 0.0;
                double prevZr = 0.0;
                double prevZi = 0.0;

                if (useDeepExpCpu)
                {
                    CpuComplexExp d = MakeComplexExp(
                        (refPosY - static_cast<double>(py)) * stepYMant,
                        (static_cast<double>(px) - refPosX) * stepXMant,
                        spanExp);
                    CpuComplexExp prevD{};

                    while (iter < maxIter)
                    {
                        if (inPerturbation)
                        {
                            const double rx = orbitPtr[m].x;
                            const double ry = orbitPtr[m].y;
                            const CpuComplexExp refZ = MakeComplexExp(rx, ry, 0);
                            const CpuComplexExp z = AddExp(refZ, d);

                            if (ExceedsBailoutExp(z, bailoutRadius2, escapedZx, escapedZy))
                            {
                                if (useOrbitColor && !useDem && iter > 0)
                                {
                                    orbitColor.Sample(escapedZx, escapedZy, escapedZx * escapedZx + escapedZy * escapedZy);
                                }
                                if (m > 0)
                                {
                                    ToDoubleExp(
                                        AddExp(MakeComplexExp(orbitPtr[m - 1].x, orbitPtr[m - 1].y, 0), prevD),
                                        escapedPrevZx, escapedPrevZy);
                                }
                                else
                                {
                                    escapedPrevZx = 0.0;
                                    escapedPrevZy = 0.0;
                                }
                                break;
                            }

                            if (m == refLen)
                            {
                                inPerturbation = false;
                                ToDoubleExp(z, zr, zi);
                                if (m > 0)
                                {
                                    ToDoubleExp(
                                        AddExp(MakeComplexExp(orbitPtr[m - 1].x, orbitPtr[m - 1].y, 0), prevD),
                                        prevZr, prevZi);
                                }
                                else
                                {
                                    prevZr = 0.0;
                                    prevZi = 0.0;
                                }
                                continue;
                            }

                            double zxD = 0.0;
                            double zyD = 0.0;
                            if (useOrbitColor || useInteriorColor)
                            {
                                ToDoubleExp(z, zxD, zyD);
                                const double mod2D = zxD * zxD + zyD * zyD;
                                if (iter > 0)
                                {
                                    if (useOrbitColor && !useDem) orbitColor.Sample(zxD, zyD, mod2D);
                                    if (useInteriorColor) interiorAcc.Sample(iter, mod2D);
                                }
                            }
                            if (useDem) dem.Step(FractalType::Phoenix, zxD, zyD);

                            const CpuComplexExp nextD = SubExp(MulExp(AddExp(refZ, z), d), ScaleExp(prevD, 0.5));
                            prevD = d;
                            d = nextD;
                            ++m;
                            ++iter;
                        }
                        else
                        {
                            const double mod2 = zr * zr + zi * zi;
                            if (iter > 0)
                            {
                                if (useOrbitColor && !useDem) orbitColor.Sample(zr, zi, mod2);
                                if (useInteriorColor) interiorAcc.Sample(iter, mod2);
                            }
                            if (!std::isfinite(mod2) || mod2 > bailoutRadius2)
                            {
                                escapedZx = zr;
                                escapedZy = zi;
                                escapedPrevZx = prevZr;
                                escapedPrevZy = prevZi;
                                break;
                            }
                            if (useDem) dem.Step(FractalType::Phoenix, zr, zi);
                            const double nextZr = zr * zr - zi * zi + 0.5667 - 0.5 * prevZr;
                            const double nextZi = 2.0 * zr * zi - 0.5 * prevZi;
                            prevZr = zr;
                            prevZi = zi;
                            zr = nextZr;
                            zi = nextZi;
                            ++iter;
                        }
                    }

                    if (iter >= maxIter && useInteriorColor && maxIter > 0)
                    {
                        double fzr = zr, fzi = zi;
                        if (inPerturbation)
                        {
                            const int cm = std::min(m, refLen);
                            ToDoubleExp(AddExp(MakeComplexExp(orbitPtr[cm].x, orbitPtr[cm].y, 0), d), fzr, fzi);
                        }
                        interiorAcc.Sample(maxIter, fzr * fzr + fzi * fzi);
                    }

                    if (iter >= maxIter && interiorMode == InteriorColoringMode::InteriorDistance)
                    {
                        if (inPerturbation)
                        {
                            const int cm = std::min(m, refLen);
                            ToDoubleExp(AddExp(MakeComplexExp(orbitPtr[cm].x, orbitPtr[cm].y, 0), d), zr, zi);
                            if (cm > 0)
                            {
                                ToDoubleExp(
                                    AddExp(MakeComplexExp(orbitPtr[cm - 1].x, orbitPtr[cm - 1].y, 0), prevD),
                                    prevZr, prevZi);
                            }
                            else
                            {
                                prevZr = 0.0;
                                prevZi = 0.0;
                            }
                        }
                        const int fallbackP = std::clamp(interiorAcc.atomPeriod, 1, 256);
                        const int p = detail::DetectStandardPrimitivePeriod(
                            FractalType::Phoenix, zr, zi, prevZr, prevZi, 0.0, 0.0, fallbackP);
                        interiorLogMult = detail::ComputeStandardCycleLogMultiplier(
                            FractalType::Phoenix, zr, zi, prevZr, prevZi, 0.0, 0.0, p);
                        hasInteriorLogMult = true;
                    }
                }
                else
                {
                    dx = dcy;
                    dy = dcx;
                    prevDx = 0.0;
                    prevDy = 0.0;

                    while (iter < maxIter)
                    {
                        if (inPerturbation)
                        {
                            const double rx = orbitPtr[m].x;
                            const double ry = orbitPtr[m].y;
                            const double zx = rx + dx;
                            const double zy = ry + dy;
                            const double mod2 = zx * zx + zy * zy;

                            if (!std::isfinite(mod2) || mod2 > bailoutRadius2)
                            {
                                if (useOrbitColor && !useDem && iter > 0)
                                {
                                    orbitColor.Sample(zx, zy, mod2);
                                }
                                escapedZx = zx;
                                escapedZy = zy;
                                escapedPrevZx = (m > 0) ? (orbitPtr[m - 1].x + prevDx) : 0.0;
                                escapedPrevZy = (m > 0) ? (orbitPtr[m - 1].y + prevDy) : 0.0;
                                break;
                            }

                            if (m == refLen)
                            {
                                inPerturbation = false;
                                zr = zx;
                                zi = zy;
                                prevZr = (m > 0) ? (orbitPtr[m - 1].x + prevDx) : 0.0;
                                prevZi = (m > 0) ? (orbitPtr[m - 1].y + prevDy) : 0.0;
                                continue;
                            }

                            if (iter > 0)
                            {
                                if (useOrbitColor && !useDem) orbitColor.Sample(zx, zy, mod2);
                                if (useInteriorColor) interiorAcc.Sample(iter, mod2);
                            }
                            if (useDem) dem.Step(FractalType::Phoenix, zx, zy);

                            detail::StepPerturbationDelta(
                                FractalType::Phoenix, rx, ry, zx, zy, dcx, dcy, dx, dy, prevDx, prevDy);
                            m++;
                            iter++;
                        }
                        else
                        {
                            const double mod2 = zr * zr + zi * zi;
                            if (iter > 0)
                            {
                                if (useOrbitColor && !useDem) orbitColor.Sample(zr, zi, mod2);
                                if (useInteriorColor) interiorAcc.Sample(iter, mod2);
                            }
                            if (!std::isfinite(mod2) || mod2 > bailoutRadius2)
                            {
                                escapedZx = zr;
                                escapedZy = zi;
                                escapedPrevZx = prevZr;
                                escapedPrevZy = prevZi;
                                break;
                            }
                            if (useDem) dem.Step(FractalType::Phoenix, zr, zi);
                            const double nextZr = zr * zr - zi * zi + 0.5667 - 0.5 * prevZr;
                            const double nextZi = 2.0 * zr * zi - 0.5 * prevZi;
                            prevZr = zr;
                            prevZi = zi;
                            zr = nextZr;
                            zi = nextZi;
                            iter++;
                        }
                    }

                    if (iter >= maxIter && useInteriorColor && maxIter > 0)
                    {
                        double fzr = zr, fzi = zi;
                        if (inPerturbation)
                        {
                            const int cm = std::min(m, refLen);
                            fzr = orbitPtr[cm].x + dx;
                            fzi = orbitPtr[cm].y + dy;
                        }
                        interiorAcc.Sample(maxIter, fzr * fzr + fzi * fzi);
                    }

                    if (iter >= maxIter && interiorMode == InteriorColoringMode::InteriorDistance)
                    {
                        if (inPerturbation)
                        {
                            const int cm = std::min(m, refLen);
                            zr = orbitPtr[cm].x + dx;
                            zi = orbitPtr[cm].y + dy;
                            prevZr = (cm > 0) ? (orbitPtr[cm - 1].x + prevDx) : 0.0;
                            prevZi = (cm > 0) ? (orbitPtr[cm - 1].y + prevDy) : 0.0;
                        }
                        const int fallbackP = std::clamp(interiorAcc.atomPeriod, 1, 256);
                        const int p = detail::DetectStandardPrimitivePeriod(
                            FractalType::Phoenix, zr, zi, prevZr, prevZi, 0.0, 0.0, fallbackP);
                        interiorLogMult = detail::ComputeStandardCycleLogMultiplier(
                            FractalType::Phoenix, zr, zi, prevZr, prevZi, 0.0, 0.0, p);
                        hasInteriorLogMult = true;
                    }
                }
            }
            else
            {
                while (iter < maxIter)
                {
                    double rx = orbitPtr[m].x;
                    double ry = orbitPtr[m].y;
                    const double zx = rx + dx;
                    const double zy = ry + dy;
                    const double mod2 = zx * zx + zy * zy;

                    if (iter > 0)
                    {
                        if (useOrbitColor && !useDem) orbitColor.Sample(zx, zy, mod2);
                        if (useInteriorColor) interiorAcc.Sample(iter, mod2);
                    }

                    if (!std::isfinite(mod2) || mod2 > bailoutRadius2)
                    {
                        escapedZx = zx;
                        escapedZy = zy;
                        break;
                    }

                    if (useDem)
                    {
                        dem.Step(type, zx, zy);
                    }

                    if (m == refLen || (m > 0 && detail::ShouldRebaseScaled(rx, ry, dx, dy)))
                    {
                        dx = zx;
                        dy = zy;
                        m = 0;
                        rx = 0.0;
                        ry = 0.0;
                    }

                    detail::StepPerturbationDelta(
                        type, rx, ry, zx, zy, dcx, dcy, dx, dy, prevDx, prevDy);
                    m++;
                    iter++;
                }

                if (iter >= maxIter && useInteriorColor && maxIter > 0 && refLen > 0)
                {
                    const int cm = std::min(m, refLen);
                    const double fzx = orbitPtr[cm].x + dx;
                    const double fzy = orbitPtr[cm].y + dy;
                    interiorAcc.Sample(maxIter, fzx * fzx + fzy * fzy);
                }

                if (iter >= maxIter && interiorMode == InteriorColoringMode::InteriorDistance && refLen > 0)
                {
                    const int pFallback = std::clamp(interiorAcc.atomPeriod, 1, 256);
                    const int maxSteps = std::max(pFallback, 64);
                    double z0x = 0.0, z0y = 0.0;
                    double runningLogMult = 0.0;
                    double bestD2 = 1e30;
                    double bestLogMult = 0.0;
                    double fallbackLogMult = 0.0;
                    for (int step = 0; step <= maxSteps; ++step)
                    {
                        double rx = orbitPtr[m].x;
                        double ry = orbitPtr[m].y;
                        const double zx = rx + dx;
                        const double zy = ry + dy;
                        const double mod2 = zx * zx + zy * zy;
                        if (!std::isfinite(mod2))
                        {
                            interiorLogMult = 0.0;
                            break;
                        }
                        if (step == 0)
                        {
                            z0x = zx;
                            z0y = zy;
                        }
                        else
                        {
                            const double dzx = zx - z0x;
                            const double dzy = zy - z0y;
                            const double d2 = dzx * dzx + dzy * dzy;
                            if (step <= 64)
                            {
                                if (d2 < 1e-8)
                                {
                                    interiorLogMult = runningLogMult;
                                    break;
                                }
                                if (d2 < bestD2)
                                {
                                    bestD2 = d2;
                                    bestLogMult = runningLogMult;
                                }
                            }
                            if (step == pFallback)
                            {
                                fallbackLogMult = runningLogMult;
                            }
                            if (step == 64)
                            {
                                if (bestD2 < 1e-4)
                                {
                                    interiorLogMult = bestLogMult;
                                    break;
                                }
                                if (pFallback <= 64)
                                {
                                    interiorLogMult = fallbackLogMult;
                                    break;
                                }
                            }
                            if (step == maxSteps)
                            {
                                interiorLogMult = runningLogMult;
                                break;
                            }
                        }
                        runningLogMult += (type == FractalType::CubicMultibrot)
                            ? std::log(std::max(3.0 * mod2, 1e-60))
                            : (0.5 * std::log(std::max(4.0 * mod2, 1e-60)));
                        if (m == refLen || (m > 0 && detail::ShouldRebaseScaled(rx, ry, dx, dy)))
                        {
                            dx = zx;
                            dy = zy;
                            m = 0;
                            rx = 0.0;
                            ry = 0.0;
                        }
                        detail::StepPerturbationDelta(
                            type, rx, ry, zx, zy, dcx, dcy, dx, dy, prevDx, prevDy);
                        ++m;
                    }
                    hasInteriorLogMult = true;
                }
            }

            if (iter >= maxIter)
            {
                if (!useInteriorColor) return -1.0f;
                switch (interiorMode)
                {
                case InteriorColoringMode::AtomDomain:
                    return interiorAcc.FinishAtomDomain();
                case InteriorColoringMode::MinOrbit:
                    return interiorAcc.FinishMinOrbit();
                case InteriorColoringMode::InteriorDistance:
                    return detail::InteriorColorAccumulator::FinishInteriorDistanceFromLogMult(
                        hasInteriorLogMult ? interiorLogMult : 0.0);
                case InteriorColoringMode::Solid:
                default:
                    return -1.0f;
                }
            }

            if (useDem)
            {
                return dem.FinishDem(type, escapedZx, escapedZy, logDemRefStep);
            }

            if (useOrbitColor)
            {
                return orbitColor.Finish(type, iter, escapedZx * escapedZx + escapedZy * escapedZy, bailoutRadius2, smooth);
            }

            if (smooth)
            {
                // Perform up to 3 extra post-bailout iterations so |z| is large enough (|z| >= ~65536)
                // that the +c term in z_{n+1} = z_n^2 + c has zero float-precision effect (< 1e-9) across
                // integer iteration boundaries, matching standard Compute() with zero contour seams.
                return detail::ComputeSmoothEscapeIteration(
                    type, iter, escapedZx, escapedZy, escapedPrevZx, escapedPrevZy,
                    refCxDouble + dcx, refCyDouble + dcy, invLn2);
            }

            return static_cast<float>(iter);
        };

#if defined(_M_ARM64)
        auto finishMandelbrotDeepResult = [&](const detail::PerturbationResult& res, double dcx, double dcy) noexcept -> float
        {
            if (res.iterations >= maxIter) return -1.0f;
            if (!smooth) return static_cast<float>(res.iterations);
            return detail::ComputeSmoothEscapeIteration(
                FractalType::Mandelbrot, res.iterations, res.x, res.y, 0.0, 0.0,
                refCxDouble + dcx, refCyDouble + dcy, invLn2);
        };

        auto evalDeepMandelbrotPair = [&](double px0, double px1, double py, float outSamples[2]) noexcept
        {
            if (cancelToken && cancelToken->load(std::memory_order_relaxed))
            {
                outSamples[0] = -1.0f;
                outSamples[1] = -1.0f;
                return;
            }
            const double dcy = (refPosY - py) * stepY;
            const double dcx0 = (px0 - refPosX) * stepX;
            const double dcx1 = (px1 - refPosX) * stepX;
            detail::PerturbationResult res0, res1;
            if (bla.Enabled())
            {
                detail::EvalMandelbrotPerturbationPair<true>(orbitPtr, refLen, maxIter, dcx0, dcx1, dcy, bla, res0, res1);
                if (res0.replay != detail::ReplayReason::None && res1.replay != detail::ReplayReason::None)
                {
                    detail::EvalMandelbrotPerturbationPair<false>(orbitPtr, refLen, maxIter, dcx0, dcx1, dcy, bla, res0, res1);
                }
                else
                {
                    if (res0.replay != detail::ReplayReason::None)
                        res0 = detail::EvalMandelbrotPerturbation<false>(orbitPtr, refLen, maxIter, dcx0, dcy, bla);
                    if (res1.replay != detail::ReplayReason::None)
                        res1 = detail::EvalMandelbrotPerturbation<false>(orbitPtr, refLen, maxIter, dcx1, dcy, bla);
                }
            }
            else
            {
                detail::EvalMandelbrotPerturbationPair<false>(orbitPtr, refLen, maxIter, dcx0, dcx1, dcy, bla, res0, res1);
            }
            outSamples[0] = finishMandelbrotDeepResult(res0, dcx0, dcy);
            outSamples[1] = finishMandelbrotDeepResult(res1, dcx1, dcy);
        };

        auto evalDeepMandelbrotQuad = [&](const double pxCoords[4], double py01, double py23, float outSamples[4]) noexcept -> int
        {
            if (cancelToken && cancelToken->load(std::memory_order_relaxed))
            {
                outSamples[0] = outSamples[1] = outSamples[2] = outSamples[3] = -1.0f;
                return 0;
            }
            const double dcy01 = (refPosY - py01) * stepY;
            const double dcy23 = (refPosY - py23) * stepY;
            const double dcxCoords[4]{
                (pxCoords[0] - refPosX) * stepX,
                (pxCoords[1] - refPosX) * stepX,
                (pxCoords[2] - refPosX) * stepX,
                (pxCoords[3] - refPosX) * stepX
            };
            detail::PerturbationResult res[4];
            int quadSteps = 0;
            if (bla.Enabled())
            {
                quadSteps = detail::EvalMandelbrotPerturbationQuad<true>(
                    orbitPtr, refLen, maxIter, dcxCoords, dcy01, dcy23, bla, res);
                const bool r0 = res[0].replay != detail::ReplayReason::None;
                const bool r1 = res[1].replay != detail::ReplayReason::None;
                const bool r2 = res[2].replay != detail::ReplayReason::None;
                const bool r3 = res[3].replay != detail::ReplayReason::None;
                if (r0 && r1 && r2 && r3)
                {
                    quadSteps += detail::EvalMandelbrotPerturbationQuad<false>(
                        orbitPtr, refLen, maxIter, dcxCoords, dcy01, dcy23, bla, res);
                }
                else
                {
                    if (r0 && r1)
                    {
                        detail::EvalMandelbrotPerturbationPair<false>(
                            orbitPtr, refLen, maxIter, dcxCoords[0], dcxCoords[1], dcy01, bla, res[0], res[1]);
                    }
                    else
                    {
                        if (r0) res[0] = detail::EvalMandelbrotPerturbation<false>(orbitPtr, refLen, maxIter, dcxCoords[0], dcy01, bla);
                        if (r1) res[1] = detail::EvalMandelbrotPerturbation<false>(orbitPtr, refLen, maxIter, dcxCoords[1], dcy01, bla);
                    }
                    if (r2 && r3)
                    {
                        detail::EvalMandelbrotPerturbationPair<false>(
                            orbitPtr, refLen, maxIter, dcxCoords[2], dcxCoords[3], dcy23, bla, res[2], res[3]);
                    }
                    else
                    {
                        if (r2) res[2] = detail::EvalMandelbrotPerturbation<false>(orbitPtr, refLen, maxIter, dcxCoords[2], dcy23, bla);
                        if (r3) res[3] = detail::EvalMandelbrotPerturbation<false>(orbitPtr, refLen, maxIter, dcxCoords[3], dcy23, bla);
                    }
                }
            }
            else
            {
                quadSteps = detail::EvalMandelbrotPerturbationQuad<false>(
                    orbitPtr, refLen, maxIter, dcxCoords, dcy01, dcy23, bla, res);
            }
            outSamples[0] = finishMandelbrotDeepResult(res[0], dcxCoords[0], dcy01);
            outSamples[1] = finishMandelbrotDeepResult(res[1], dcxCoords[1], dcy01);
            outSamples[2] = finishMandelbrotDeepResult(res[2], dcxCoords[2], dcy23);
            outSamples[3] = finishMandelbrotDeepResult(res[3], dcxCoords[3], dcy23);
            return quadSteps;
        };
#endif

        if (executionMode == ExecutionMode::Automatic &&
            type == FractalType::Mandelbrot &&
            !useOrbitColor &&
            !useInteriorColor &&
            !useDeepExpCpu &&
            (config.renderStride <= 1 || width < 8 || height < 8))
        {
            constexpr int kSegmentWidth = 64;
            const int segmentsPerRow = std::max(1, (width + kSegmentWidth - 1) / kSegmentWidth);
            const int totalSegments = height * segmentsPerRow;
            #pragma omp parallel for schedule(dynamic, 1)
            for (int seg = 0; seg < totalSegments; ++seg)
            {
                if (cancelToken && cancelToken->load(std::memory_order_relaxed)) continue;
                const int py = seg / segmentsPerRow;
                const int pxStart = (seg % segmentsPerRow) * kSegmentWidth;
                const int pxEnd = std::min(width, pxStart + kSegmentWidth);
                float* row = outIterations.data() + static_cast<size_t>(py) * width;
                const double pyDouble = static_cast<double>(py);
                const double dcy = (refPosY - pyDouble) * stepY;
                int px = pxStart;
                auto tryCertifyRemainder = [&]() noexcept
                {
                    auto tryCertify = [&](int count) noexcept -> bool
                    {
                        const int firstP = px, lastP = px + count - 1;
                        const double dcxMid = (0.5 * (firstP + lastP) - refPosX) * stepX;
                        const double halfSpan = 0.5 * static_cast<double>(lastP - firstP) * stepX;
                        if (!detail::CertifyMandelbrotDeepInteriorStrip(
                            orbitPtr, refLen, maxIter, dcxMid, dcy, halfSpan)) return false;
                        std::fill(row + firstP, row + lastP + 1, -1.0f);
                        px += count;
                        return true;
                    };
                    if (tryCertify(std::min(16, pxEnd - px)) && px + 8 <= pxEnd)
                    {
                        tryCertify(pxEnd - px);
                    }
                };
#if defined(_M_ARM64)
                while (px + 3 < pxEnd)
                {
                    if (cancelToken && cancelToken->load(std::memory_order_relaxed)) break;
                    const double pxCoords[4]{
                        static_cast<double>(px),
                        static_cast<double>(px + 1),
                        static_cast<double>(px + 2),
                        static_cast<double>(px + 3)
                    };
                    const int quadSteps = evalDeepMandelbrotQuad(pxCoords, pyDouble, pyDouble, row + px);
                    const bool allInterior = row[px] < 0.0f && row[px + 1] < 0.0f &&
                        row[px + 2] < 0.0f && row[px + 3] < 0.0f;
                    px += 4;
                    if (allInterior && px + 8 <= pxEnd && quadSteps * ((pxEnd - px) / 4) >= maxIter * 2)
                    {
                        tryCertifyRemainder();
                    }
                }
                for (; px + 1 < pxEnd; px += 2)
                {
                    if (cancelToken && cancelToken->load(std::memory_order_relaxed)) break;
                    evalDeepMandelbrotPair(static_cast<double>(px), static_cast<double>(px + 1), pyDouble, row + px);
                }
                if (px < pxEnd) row[px] = evalDeepPixel(px, py);
#else
                int consecutiveInterior = 0;
                while (px < pxEnd)
                {
                    if (cancelToken && cancelToken->load(std::memory_order_relaxed)) break;
                    const float val = evalDeepPixel(px, py);
                    row[px] = val;
                    ++px;
                    if (val < 0.0f)
                    {
                        ++consecutiveInterior;
                        if (consecutiveInterior >= 4 && maxIter >= 64 && px + 8 <= pxEnd)
                        {
                            tryCertifyRemainder();
                            consecutiveInterior = 0;
                        }
                    }
                    else
                    {
                        consecutiveInterior = 0;
                    }
                }
#endif
            }
        }
        else
        {
            detail::ExecuteRenderPass(
                width,
                height,
                config.renderStride,
                config.edgeRefine,
                smooth,
                type,
                outIterations,
                cancelToken,
                evalDeepPixel);
        }

#if defined(_M_ARM64)
        if (executionMode == ExecutionMode::Automatic &&
            type == FractalType::Mandelbrot &&
            !useOrbitColor &&
            !useInteriorColor &&
            !useDeepExpCpu)
        {
            detail::RefineSubpixelsQuads(width, height, smooth, type, outIterations, sampleWeights,
                subpixelSamples, cancelToken,
                [&](double px0, double px1, double py0, double py1, float outSamples[4])
                {
                    const double pxCoords[4]{ px0, px1, px0, px1 };
                    evalDeepMandelbrotQuad(pxCoords, py0, py1, outSamples);
                });
        }
        else
#endif
        {
            detail::RefineSubpixels(width, height, smooth, type, outIterations, sampleWeights,
                subpixelSamples, cancelToken, evalDeepPixel);
        }

        const auto endTime = std::chrono::high_resolution_clock::now();
        const std::chrono::duration<double, std::milli> elapsed = endTime - startTime;
        return elapsed.count();
    }
}
