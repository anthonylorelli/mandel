#ifndef FRACTAL_PERTURB_LDS_COMMON_HLSLI
#define FRACTAL_PERTURB_LDS_COMMON_HLSLI

#include "OrbitColor.hlsli"
#include "PerturbCommon.hlsli"
#include "WorkgroupCompact.hlsli"

#define LDS_ORBIT_SIZE 2048u

cbuffer Params : register(b0)
{
    uint width;
    uint height;
    uint maxIter;
    uint refLen;
    uint fractalType;
    uint smoothFlag;
    uint checkCardioid;
    uint needScaleCheck;
    uint rowOffset;
    uint subpixelTotal;
    float refCx;
    float refCy;
    uint outRowOffset, coloringMode, interiorMode;
    float logDemRefStep;
    uint skipX0, skipY0, skipX1, skipY1;
};

Buffer<float2> OrbitFast : register(t0);
Buffer<float> ColCoords : register(t1);
Buffer<float> RowCoords : register(t2);
Buffer<uint> SubpixelIndices : register(t4);
Buffer<uint> SubpixelCountSrv : register(t7);
RWStructuredBuffer<float> OutIters : register(u0);
RWStructuredBuffer<float> OutSubpixelsFlat : register(u1);

groupshared float2 s_orbit[LDS_ORBIT_SIZE];

uint LoadLdsOrbit512(uint gi)
{
    uint sharedLim = min(refLen + 1u, LDS_ORBIT_SIZE);
    for (uint i = gi; i < sharedLim; i += 512u)
        s_orbit[i] = OrbitFast[i];
    return sharedLim;
}

float EvalPerturbLds(float dcx, float dcy, uint sharedLim)
{
    if (checkCardioid != 0u && interiorMode == 0u && IsInMandelbrotCardioidOrBulbPerturb(refCx + dcx, refCy + dcy))
        return -1.0f;

    float dx = 0.0f, dy = 0.0f;
    uint m = 0u;
    uint iter = 0u;
    float escZx = 0.0f, escZy = 0.0f;
    uint ldsStop = min(refLen, LDS_ORBIT_SIZE);
    bool useDem = (coloringMode == 5u);
    bool useInterior = (interiorMode != 0u);
    float effBailout2 = (coloringMode == 1u) ? 1e6f : (useDem ? 65536.0f : 16.0f);
    float stripeSum = 0.0f, prevStripeSum = 0.0f, minDist = 1e30f;
    uint stripeCount = 0u;
    float dzr = 0.0f, dzi = 0.0f, prevDzr = 0.0f, prevDzi = 0.0f;
    float4 jac = float4(0.0f, 0.0f, 0.0f, 0.0f);
    int dzExp = 0;
    float intMinMod2 = 1e30f;
    uint atomPeriod = 0u;
    float superConvPhase = -1.0f;
    float interiorLogMult = 0.0f;

    if (fractalType == 0u)
    {
        [loop]
        while (iter < maxIter)
        {
            if (coloringMode == 0u && interiorMode == 0u && needScaleCheck == 0u && m > 0u && m < ldsStop)
            {
                uint endIter = iter + min(maxIter - iter, ldsStop - m);
                [loop]
                while (iter < endIter)
                {
                    float2 r = s_orbit[m];
                    float zx = r.x + dx;
                    float zy = r.y + dy;
                    float mod2 = zx * zx + zy * zy;
                    float dz2 = dx * dx + dy * dy;
                    if (!IsFiniteF(mod2) || mod2 > 16.0f || mod2 < dz2) break;
                    float sx = r.x + zx;
                    float sy = r.y + zy;
                    float nextDx = sx * dx - sy * dy + dcx;
                    dy = sx * dy + sy * dx + dcy;
                    dx = nextDx;
                    ++m;
                    ++iter;
                }
                if (iter >= maxIter) break;
            }

            float2 r = (m < sharedLim) ? s_orbit[m] : OrbitFast[m];
            float rx = r.x, ry = r.y;
            float zx = rx + dx;
            float zy = ry + dy;
            float mod2 = zx * zx + zy * zy;
            if (iter > 0u)
            {
                if (coloringMode != 0u && !useDem)
                {
                    SampleOrbitColor(coloringMode, zx, zy, mod2, stripeSum, prevStripeSum, stripeCount, minDist);
                }
                if (useInterior)
                {
                    SampleInteriorGpu(interiorMode, iter, mod2, intMinMod2, atomPeriod, superConvPhase);
                }
            }
            if (!IsFiniteF(mod2) || mod2 > effBailout2) { escZx = zx; escZy = zy; break; }

            if (useDem)
            {
                StepDemComplexGpu(0u, false, zx, zy, dzr, dzi, prevDzr, prevDzi, dzExp);
            }

            bool doRebase = (m == refLen);
            if (!doRebase && m > 0u)
            {
                doRebase = (needScaleCheck != 0u)
                    ? ShouldRebaseScaled(rx, ry, dx, dy)
                    : (mod2 < (dx * dx + dy * dy));
            }
            if (doRebase)
            {
                dx = zx; dy = zy; m = 0u; rx = 0.0f; ry = 0.0f;
            }
            float sx = rx + zx;
            float sy = ry + zy;
            float nextDx = sx * dx - sy * dy + dcx;
            dy = sx * dy + sy * dx + dcy;
            dx = nextDx;
            ++m;
            ++iter;
        }

        if (iter >= maxIter && useInterior && maxIter > 0u && refLen > 0u)
        {
            uint cm = min(m, refLen);
            float2 rFin = (cm < sharedLim) ? s_orbit[cm] : OrbitFast[cm];
            float fzx = rFin.x + dx;
            float fzy = rFin.y + dy;
            SampleInteriorGpu(interiorMode, maxIter, fzx * fzx + fzy * fzy, intMinMod2, atomPeriod, superConvPhase);
        }

        if (iter >= maxIter && interiorMode == 3u && refLen > 0u)
        {
            uint pFallback = clamp(atomPeriod, 1u, 256u);
            uint maxSteps = max(pFallback, 64u);
            float z0x = 0.0f, z0y = 0.0f;
            float runningLogMult = 0.0f;
            float bestD2 = 1e30f;
            float bestLogMult = 0.0f;
            float fallbackLogMult = 0.0f;
            [loop]
            for (uint step = 0u; step <= maxSteps; ++step)
            {
                float2 r = (m < sharedLim) ? s_orbit[m] : OrbitFast[m];
                float rx = r.x, ry = r.y;
                float zx = rx + dx;
                float zy = ry + dy;
                float mod2 = zx * zx + zy * zy;
                if (!IsFiniteF(mod2))
                {
                    interiorLogMult = 0.0f;
                    break;
                }
                if (step == 0u)
                {
                    z0x = zx;
                    z0y = zy;
                }
                else
                {
                    float dzx = zx - z0x;
                    float dzy = zy - z0y;
                    float d2 = dzx * dzx + dzy * dzy;
                    if (step <= 64u)
                    {
                        if (d2 < 1e-8f)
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
                    if (step == 64u)
                    {
                        if (bestD2 < 1e-4f)
                        {
                            interiorLogMult = bestLogMult;
                            break;
                        }
                        if (pFallback <= 64u)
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
                runningLogMult += 0.5f * log(max(4.0f * mod2, 1e-30f));
                bool doRebase = (m == refLen);
                if (!doRebase && m > 0u)
                {
                    doRebase = (needScaleCheck != 0u)
                        ? ShouldRebaseScaled(rx, ry, dx, dy)
                        : (mod2 < (dx * dx + dy * dy));
                }
                if (doRebase)
                {
                    dx = zx; dy = zy; m = 0u; rx = 0.0f; ry = 0.0f;
                }
                float sx = rx + zx;
                float sy = ry + zy;
                float nextDx = sx * dx - sy * dy + dcx;
                dy = sx * dy + sy * dx + dcy;
                dx = nextDx;
                ++m;
            }
        }
    }
    else
    {
        [loop]
        while (iter < maxIter)
        {
            if (coloringMode == 0u && interiorMode == 0u && needScaleCheck == 0u && m > 0u && m < ldsStop)
            {
                uint endIter = iter + min(maxIter - iter, ldsStop - m);
                if (fractalType == 1u)
                {
                    [loop]
                    while (iter < endIter)
                    {
                        float2 r = s_orbit[m];
                        float zx = r.x + dx, zy = r.y + dy;
                        float mod2 = zx * zx + zy * zy;
                        if (!IsFiniteF(mod2) || mod2 > 16.0f || mod2 < (dx * dx + dy * dy)) break;
                        float sx = r.x + zx, sy = r.y + zy;
                        float daX = DiffAbsF(r.x, dx), daY = DiffAbsF(r.y, dy);
                        float nextDx = sx * dx - sy * dy + dcx;
                        dy = -2.0f * (abs(r.x) * daY + abs(r.y) * daX + daX * daY) + dcy;
                        dx = nextDx;
                        ++m; ++iter;
                    }
                }
                else if (fractalType == 2u)
                {
                    [loop]
                    while (iter < endIter)
                    {
                        float2 r = s_orbit[m];
                        float zx = r.x + dx, zy = r.y + dy;
                        float mod2 = zx * zx + zy * zy;
                        if (!IsFiniteF(mod2) || mod2 > 16.0f || mod2 < (dx * dx + dy * dy)) break;
                        float sx = r.x + zx, sy = r.y + zy;
                        float nextDx = sx * dx - sy * dy + dcx;
                        dy = -(sx * dy + sy * dx) + dcy;
                        dx = nextDx;
                        ++m; ++iter;
                    }
                }
                else
                {
                    [loop]
                    while (iter < endIter)
                    {
                        float2 r = s_orbit[m];
                        float zx = r.x + dx, zy = r.y + dy;
                        float mod2 = zx * zx + zy * zy;
                        if (!IsFiniteF(mod2) || mod2 > 16.0f || mod2 < (dx * dx + dy * dy)) break;
                        float sx = r.x + zx, sy = r.y + zy;
                        float daX = DiffAbsF(r.x, dx), daY = DiffAbsF(r.y, dy);
                        float nextDx = DiffAbsF((r.x - r.y) * (r.x + r.y), sx * dx - sy * dy) + dcx;
                        dy = -2.0f * (abs(r.x) * daY + abs(r.y) * daX + daX * daY) + dcy;
                        dx = nextDx;
                        ++m; ++iter;
                    }
                }
                if (iter >= maxIter) break;
            }

            float2 r = (m < sharedLim) ? s_orbit[m] : OrbitFast[m];
            float rx = r.x, ry = r.y;
            float zx = rx + dx;
            float zy = ry + dy;
            float mod2 = zx * zx + zy * zy;
            if (iter > 0u)
            {
                if (coloringMode != 0u && !useDem)
                {
                    SampleOrbitColor(coloringMode, zx, zy, mod2, stripeSum, prevStripeSum, stripeCount, minDist);
                }
                if (useInterior)
                {
                    SampleInteriorGpu(interiorMode, iter, mod2, intMinMod2, atomPeriod, superConvPhase);
                }
            }
            if (!IsFiniteF(mod2) || mod2 > effBailout2) { escZx = zx; escZy = zy; break; }

            if (useDem)
            {
                StepDemJacobianGpu(fractalType, false, zx, zy, jac, dzExp);
            }

            bool doRebase = (m == refLen);
            if (!doRebase && m > 0u)
            {
                doRebase = (needScaleCheck != 0u)
                    ? ShouldRebaseScaled(rx, ry, dx, dy)
                    : (mod2 < (dx * dx + dy * dy));
            }
            if (doRebase)
            {
                dx = zx; dy = zy; m = 0u; rx = 0.0f; ry = 0.0f;
            }

            float sx = rx + zx;
            float sy = ry + zy;
            if (fractalType == 1u)
            {
                float daX = DiffAbsF(rx, dx);
                float daY = DiffAbsF(ry, dy);
                float nextDx = sx * dx - sy * dy + dcx;
                dy = -2.0f * (abs(rx) * daY + abs(ry) * daX + daX * daY) + dcy;
                dx = nextDx;
            }
            else if (fractalType == 2u)
            {
                float nextDx = sx * dx - sy * dy + dcx;
                dy = -(sx * dy + sy * dx) + dcy;
                dx = nextDx;
            }
            else
            {
                float daX = DiffAbsF(rx, dx);
                float daY = DiffAbsF(ry, dy);
                float nextDx = DiffAbsF((rx - ry) * (rx + ry), sx * dx - sy * dy) + dcx;
                dy = -2.0f * (abs(rx) * daY + abs(ry) * daX + daX * daY) + dcy;
                dx = nextDx;
            }
            ++m;
            ++iter;
        }

        if (iter >= maxIter && useInterior && maxIter > 0u && refLen > 0u)
        {
            uint cm = min(m, refLen);
            float2 rFin = (cm < sharedLim) ? s_orbit[cm] : OrbitFast[cm];
            float fzx = rFin.x + dx;
            float fzy = rFin.y + dy;
            SampleInteriorGpu(interiorMode, maxIter, fzx * fzx + fzy * fzy, intMinMod2, atomPeriod, superConvPhase);
        }

        if (iter >= maxIter && interiorMode == 3u && refLen > 0u)
        {
            uint pFallback = clamp(atomPeriod, 1u, 256u);
            uint maxSteps = max(pFallback, 64u);
            float z0x = 0.0f, z0y = 0.0f;
            float runningLogMult = 0.0f;
            float bestD2 = 1e30f;
            float bestLogMult = 0.0f;
            float fallbackLogMult = 0.0f;
            [loop]
            for (uint step = 0u; step <= maxSteps; ++step)
            {
                float2 r = (m < sharedLim) ? s_orbit[m] : OrbitFast[m];
                float rx = r.x, ry = r.y;
                float zx = rx + dx;
                float zy = ry + dy;
                float mod2 = zx * zx + zy * zy;
                if (!IsFiniteF(mod2))
                {
                    interiorLogMult = 0.0f;
                    break;
                }
                if (step == 0u)
                {
                    z0x = zx;
                    z0y = zy;
                }
                else
                {
                    float dzx = zx - z0x;
                    float dzy = zy - z0y;
                    float d2 = dzx * dzx + dzy * dzy;
                    if (step <= 64u)
                    {
                        if (d2 < 1e-8f)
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
                    if (step == 64u)
                    {
                        if (bestD2 < 1e-4f)
                        {
                            interiorLogMult = bestLogMult;
                            break;
                        }
                        if (pFallback <= 64u)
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
                runningLogMult += 0.5f * log(max(4.0f * mod2, 1e-30f));
                bool doRebase = (m == refLen);
                if (!doRebase && m > 0u)
                {
                    doRebase = (needScaleCheck != 0u)
                        ? ShouldRebaseScaled(rx, ry, dx, dy)
                        : (mod2 < (dx * dx + dy * dy));
                }
                if (doRebase)
                {
                    dx = zx; dy = zy; m = 0u; rx = 0.0f; ry = 0.0f;
                }
                float sx = rx + zx;
                float sy = ry + zy;
                if (fractalType == 1u)
                {
                    float daX = DiffAbsF(rx, dx);
                    float daY = DiffAbsF(ry, dy);
                    float nextDx = sx * dx - sy * dy + dcx;
                    dy = -2.0f * (abs(rx) * daY + abs(ry) * daX + daX * daY) + dcy;
                    dx = nextDx;
                }
                else if (fractalType == 2u)
                {
                    float nextDx = sx * dx - sy * dy + dcx;
                    dy = -(sx * dy + sy * dx) + dcy;
                    dx = nextDx;
                }
                else
                {
                    float daX = DiffAbsF(rx, dx);
                    float daY = DiffAbsF(ry, dy);
                    float nextDx = DiffAbsF((rx - ry) * (rx + ry), sx * dx - sy * dy) + dcx;
                    dy = -2.0f * (abs(rx) * daY + abs(ry) * daX + daX * daY) + dcy;
                    dx = nextDx;
                }
                ++m;
            }
        }
    }

    if (iter >= maxIter)
    {
        if (interiorMode == 1u) return FinishInteriorAtomDomainGpu(atomPeriod);
        if (interiorMode == 2u) return FinishInteriorMinOrbitGpu(intMinMod2);
        if (interiorMode == 3u) return FinishInteriorDistanceFromLogMultGpu(interiorLogMult);
        return -1.0f;
    }
    if (useDem)
        return FinishDemGpu(fractalType, escZx, escZy, dzr, dzi, jac, dzExp, logDemRefStep);
    if (coloringMode != 0u)
        return FinishOrbitColor(coloringMode, smoothFlag, fractalType, iter, escZx * escZx + escZy * escZy, effBailout2, stripeSum, prevStripeSum, stripeCount, minDist);
    if (smoothFlag == 0u) return float(iter);
    return FinishPerturbSmooth(fractalType, iter, escZx, escZy, refCx + dcx, refCy + dcy);
}

#endif // FRACTAL_PERTURB_LDS_COMMON_HLSLI
