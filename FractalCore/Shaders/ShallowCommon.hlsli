#ifndef FRACTAL_SHALLOW_COMMON_HLSLI
#define FRACTAL_SHALLOW_COMMON_HLSLI

#include "PhaseCurve.hlsli"
#include "OrbitColor.hlsli"
#include "WorkgroupCompact.hlsli"

cbuffer Params : register(b0)
{
    uint width;
    uint height;
    uint maxIter;
    uint smoothFlag;
    uint fractalType;
    uint juliaFlag;
    uint rowOffset;
    uint subpixelTotal;
    float juliaCx;
    float juliaCy;
    float bailout2;
    float logDemRefStep;
    uint outRowOffset, coloringMode, interiorMode, pad4;
    uint skipX0, skipY0, skipX1, skipY1;
};

Buffer<float> ColCoords : register(t0);
Buffer<float> RowCoords : register(t1);
Buffer<uint> SubpixelIndices : register(t4);
Buffer<uint> SubpixelCountSrv : register(t7);
RWStructuredBuffer<float> OutIters : register(u0);
RWStructuredBuffer<float> OutSubpixelsFlat : register(u1);

uint DetectShallowPrimitivePeriodGpu(
    uint fType, float zr, float zi, float prevZr, float prevZi, float cx, float cy, uint fallbackPeriod)
{
    uint safeFallback = clamp(fallbackPeriod, 1u, 512u);
    uint result = safeFallback;
    float tzr = zr;
    float tzi = zi;
    float tPrevZr = prevZr;
    float tPrevZi = prevZi;
    float bestD2 = 1e30f;
    uint bestK = safeFallback;
    bool found = false;
    [loop]
    for (uint k = 1u; k <= 64u; ++k)
    {
        float zr2 = tzr * tzr;
        float zi2 = tzi * tzi;
        if (fType == 0u)
        {
            tzi = 2.0f * tzr * tzi + cy;
            tzr = zr2 - zi2 + cx;
        }
        else if (fType == 1u)
        {
            tzi = -2.0f * abs(tzr * tzi) + cy;
            tzr = zr2 - zi2 + cx;
        }
        else if (fType == 2u)
        {
            tzi = -2.0f * tzr * tzi + cy;
            tzr = zr2 - zi2 + cx;
        }
        else if (fType == 3u)
        {
            tzi = 2.0f * tzr * tzi + cy;
            tzr = abs(zr2 - zi2) + cx;
        }
        else if (fType == 4u)
        {
            tzi = -2.0f * abs(tzr * tzi) + cy;
            tzr = abs(zr2 - zi2) + cx;
        }
        else if (fType == 5u)
        {
            float nextZr = tzr * (zr2 - 3.0f * zi2) + cx;
            tzi = tzi * (3.0f * zr2 - zi2) + cy;
            tzr = nextZr;
        }
        else
        {
            float nextZr = zr2 - zi2 + 0.5667f - 0.5f * tPrevZr;
            float nextZi = 2.0f * tzr * tzi - 0.5f * tPrevZi;
            tPrevZr = tzr;
            tPrevZi = tzi;
            tzr = nextZr;
            tzi = nextZi;
        }
        float dr = tzr - zr;
        float di = tzi - zi;
        float d2 = dr * dr + di * di;
        if (fType == 6u)
        {
            float pdr = tPrevZr - prevZr;
            float pdi = tPrevZi - prevZi;
            d2 += pdr * pdr + pdi * pdi;
        }
        if (!IsFiniteF(d2))
        {
            bestD2 = 1e30f;
            break;
        }
        if (d2 < 1e-8f)
        {
            result = k;
            found = true;
            break;
        }
        if (d2 < bestD2)
        {
            bestD2 = d2;
            bestK = k;
        }
    }
    if (!found && bestD2 < 1e-4f)
    {
        result = bestK;
    }
    return result;
}

float ComputeShallowCycleLogMultGpu(
    uint fType, float zr, float zi, float prevZr, float prevZi, float cx, float cy, uint period)
{
    uint p = clamp(period, 1u, 512u);
    float logMult = 0.0f;
    if (fType == 6u)
    {
        float ur = 1.0f, ui = 0.0f, pur = 0.0f, pui = 0.0f;
        uint warmup = clamp(p, 8u, 32u);
        uint totalSteps = warmup + p;
        [loop]
        for (uint step = 0u; step < totalSteps; ++step)
        {
            float nUr = 2.0f * (zr * ur - zi * ui) - 0.5f * pur;
            float nUi = 2.0f * (zr * ui + zi * ur) - 0.5f * pui;
            float norm2 = nUr * nUr + nUi * nUi + ur * ur + ui * ui;
            float invNorm = (IsFiniteF(norm2) && norm2 > 1e-30f) ? rsqrt(norm2) : 0.0f;
            if (step >= warmup)
            {
                logMult += 0.5f * log(max(norm2, 1e-30f));
            }
            pur = ur * invNorm;
            pui = ui * invNorm;
            ur = nUr * invNorm;
            ui = nUi * invNorm;

            float nextZr = zr * zr - zi * zi + 0.5667f - 0.5f * prevZr;
            float nextZi = 2.0f * zr * zi - 0.5f * prevZi;
            prevZr = zr;
            prevZi = zi;
            zr = nextZr;
            zi = nextZi;
        }
    }
    else
    {
        [loop]
        for (uint step = 0u; step < p; ++step)
        {
            float zr2 = zr * zr;
            float zi2 = zi * zi;
            float mod2 = zr2 + zi2;
            if (!IsFiniteF(mod2))
            {
                logMult = 0.0f;
                break;
            }
            if (fType == 5u)
            {
                logMult += log(max(3.0f * mod2, 1e-30f));
                float nextZr = zr * (zr2 - 3.0f * zi2) + cx;
                zi = zi * (3.0f * zr2 - zi2) + cy;
                zr = nextZr;
            }
            else
            {
                logMult += 0.5f * log(max(4.0f * mod2, 1e-30f));
                if (fType == 0u)
                {
                    zi = 2.0f * zr * zi + cy;
                    zr = zr2 - zi2 + cx;
                }
                else if (fType == 1u)
                {
                    zi = -2.0f * abs(zr * zi) + cy;
                    zr = zr2 - zi2 + cx;
                }
                else if (fType == 2u)
                {
                    zi = -2.0f * zr * zi + cy;
                    zr = zr2 - zi2 + cx;
                }
                else if (fType == 3u)
                {
                    zi = 2.0f * zr * zi + cy;
                    zr = abs(zr2 - zi2) + cx;
                }
                else
                {
                    zi = -2.0f * abs(zr * zi) + cy;
                    zr = abs(zr2 - zi2) + cx;
                }
            }
        }
    }
    return logMult;
}

float FinishSmoothEscape(uint fType, uint iter, float zr, float zi, float prevZr, float prevZi, float cx, float cy)
{
    float zr2 = zr * zr;
    float zi2 = zi * zi;
    uint sIter = iter;
    float maxExtraMod2 = (fType == 5u) ? 1e11f : 1e18f;

    [loop]
    for (uint extra = 0u; extra < 3u && IsFiniteF(zr2 + zi2) && (zr2 + zi2) < maxExtraMod2; ++extra)
    {
        if (fType == 0u)
        {
            zi = 2.0f * zr * zi + cy;
            zr = zr2 - zi2 + cx;
        }
        else if (fType == 1u)
        {
            zi = -2.0f * abs(zr * zi) + cy;
            zr = zr2 - zi2 + cx;
        }
        else if (fType == 2u)
        {
            zi = -2.0f * zr * zi + cy;
            zr = zr2 - zi2 + cx;
        }
        else if (fType == 3u)
        {
            zi = 2.0f * zr * zi + cy;
            zr = abs(zr2 - zi2) + cx;
        }
        else if (fType == 4u)
        {
            zi = -2.0f * abs(zr * zi) + cy;
            zr = abs(zr2 - zi2) + cx;
        }
        else if (fType == 5u)
        {
            float nextZr = zr * (zr2 - 3.0f * zi2) + cx;
            zi = zi * (3.0f * zr2 - zi2) + cy;
            zr = nextZr;
        }
        else
        {
            float nextZr = zr2 - zi2 + 0.5667f - 0.5f * prevZr;
            float nextZi = 2.0f * zr * zi - 0.5f * prevZi;
            prevZr = zr;
            prevZi = zi;
            zr = nextZr;
            zi = nextZi;
        }
        zr2 = zr * zr;
        zi2 = zi * zi;
        ++sIter;
    }

    float m2 = zr2 + zi2;
    if (!IsFiniteF(m2) || m2 <= 1.0f) return float(sIter);
    float logZn = log(m2) * 0.5f;
    if (!IsFiniteF(logZn) || logZn <= 0.0f) return float(sIter);
    float nu = (fType == 5u)
        ? (float(sIter) + 1.0f - log(logZn) * 0.9102392266f)
        : (float(sIter) + 1.0f - log2(logZn));
    return IsFiniteF(nu) ? max(0.0f, nu) : float(sIter);
}

float EvalShallowJulia(float xCoord, float yCoord)
{
    float result = -1.0f;
    float zr = xCoord;
    float zi = yCoord;
    float jcx = juliaCx;
    float jcy = juliaCy;
    bool useDem = (coloringMode == 5u);
    bool useInterior = (interiorMode != 0u);
    bool needDem = useDem || (interiorMode == 3u);

    if (useInterior || !(jcx == 0.0f && jcy == 0.0f && (zr * zr + zi * zi) <= 1.0f))
    {
        float chkZr = zr, chkZi = zi;
        uint chkPeriod = 8u, stepsSince = 0u;
        float stripeSum = 0.0f, prevStripeSum = 0.0f, minDist = 1e30f;
        uint stripeCount = 0u;
        float dzr = 1.0f, dzi = 0.0f, prevDzr = 0.0f, prevDzi = 0.0f;
        float4 jac = float4(1.0f, 0.0f, 0.0f, 1.0f);
        int dzExp = 0;
        float intMinMod2 = 1e30f;
        uint atomPeriod = 0u;
        float superConvPhase = -1.0f;
        uint detectedPeriod = 0u;
        uint stepsTaken = 0u;
        bool escaped = false;

        [loop]
        for (uint iter = 0u; iter < maxIter; ++iter)
        {
            float zr2 = zr * zr;
            float zi2 = zi * zi;
            float mod2 = zr2 + zi2;
            if (iter > 0u)
            {
                if (coloringMode != 0u && !useDem)
                {
                    SampleOrbitColor(coloringMode, zr, zi, mod2, stripeSum, prevStripeSum, stripeCount, minDist);
                }
                if (useInterior)
                {
                    SampleInteriorGpu(interiorMode, iter, mod2, intMinMod2, atomPeriod, superConvPhase);
                }
            }
            if (!IsFiniteF(mod2) || mod2 > bailout2)
            {
                escaped = true;
                if (useDem)
                {
                    result = FinishDemGpu(fractalType, zr, zi, dzr, dzi, jac, dzExp, logDemRefStep);
                }
                else if (coloringMode != 0u)
                {
                    result = FinishOrbitColor(coloringMode, smoothFlag, fractalType, iter, mod2, bailout2, stripeSum, prevStripeSum, stripeCount, minDist);
                }
                else if (smoothFlag == 0u)
                {
                    result = float(iter);
                }
                else
                {
                    result = FinishSmoothEscape(fractalType, iter, zr, zi, 0.0f, 0.0f, jcx, jcy);
                }
                break;
            }
            if (needDem)
            {
                if (fractalType == 1u)
                {
                    StepDemJacobianGpu(1u, true, zr, zi, jac, dzExp);
                }
                else
                {
                    StepDemComplexGpu(0u, true, zr, zi, dzr, dzi, prevDzr, prevDzi, dzExp);
                }
            }
            float nextR = zr2 - zi2 + jcx;
            zi = (fractalType == 1u) ? (-2.0f * abs(zr * zi) + jcy) : (2.0f * zr * zi + jcy);
            zr = nextR;
            stepsTaken = iter + 1u;
            if (zr == chkZr && zi == chkZi)
            {
                if (useInterior)
                {
                    SampleInteriorGpu(interiorMode, stepsTaken, zr * zr + zi * zi, intMinMod2, atomPeriod, superConvPhase);
                }
                detectedPeriod = stepsSince + 1u;
                break;
            }
            if (++stepsSince == chkPeriod)
            {
                chkZr = zr; chkZi = zi; stepsSince = 0u;
                if (chkPeriod < 1024u) chkPeriod <<= 1u;
            }
        }

        if (!escaped && useInterior)
        {
            if (detectedPeriod == 0u && maxIter > 0u)
            {
                SampleInteriorGpu(interiorMode, maxIter, zr * zr + zi * zi, intMinMod2, atomPeriod, superConvPhase);
            }
            if (interiorMode == 1u)
            {
                result = FinishInteriorAtomDomainGpu(atomPeriod);
            }
            else if (interiorMode == 2u)
            {
                result = FinishInteriorMinOrbitGpu(intMinMod2);
            }
            else if (interiorMode == 3u)
            {
                uint fallbackP = (detectedPeriod > 0u) ? min(detectedPeriod, 256u) : 32u;
                uint p = DetectShallowPrimitivePeriodGpu(fractalType, zr, zi, 0.0f, 0.0f, jcx, jcy, fallbackP);
                float logMult = ComputeShallowCycleLogMultGpu(fractalType, zr, zi, 0.0f, 0.0f, jcx, jcy, p);
                float logDz = ComputeLogDerivNormGpu(fractalType, dzr, dzi, jac, dzExp);
                result = FinishJuliaInteriorDistanceGpu(stepsTaken, p, logMult, logDz, superConvPhase);
            }
        }
    }
    return result;
}

float EvalShallowSample(float xCoord, float yCoord)
{
    float result = -1.0f;

    if (juliaFlag != 0u)
    {
        result = EvalShallowJulia(xCoord, yCoord);
    }
    else if (fractalType == 7u)
    {
        float zr = xCoord;
        float zi = yCoord;
        uint iter = 0u;
        int rootIndex = -1;
        float distSq = 0.0f;
        const float ROOT1_Y = 0.8660254038f;
        const float TOL_SQ = 1e-8f;

        [loop]
        while (iter < maxIter)
        {
            float zr2 = zr * zr;
            float zi2 = zi * zi;
            float r2 = zr2 + zi2;
            if (!IsFiniteF(r2) || r2 < 1e-36f) break;

            float d0 = (zr - 1.0f) * (zr - 1.0f) + zi2;
            if (d0 < TOL_SQ) { rootIndex = 0; distSq = d0; break; }

            float d1 = (zr + 0.5f) * (zr + 0.5f) + (zi - ROOT1_Y) * (zi - ROOT1_Y);
            if (d1 < TOL_SQ) { rootIndex = 1; distSq = d1; break; }

            float d2 = (zr + 0.5f) * (zr + 0.5f) + (zi + ROOT1_Y) * (zi + ROOT1_Y);
            if (d2 < TOL_SQ) { rootIndex = 2; distSq = d2; break; }

            float invR2 = 1.0f / r2;
            float nextZr = (2.0f / 3.0f) * zr + (1.0f / 3.0f) * ((zr2 - zi2) * invR2) * invR2;
            float nextZi = (2.0f / 3.0f) * zi - (1.0f / 3.0f) * ((2.0f * zr * zi) * invR2) * invR2;
            zr = nextZr;
            zi = nextZi;
            ++iter;
        }
        if (rootIndex >= 0 && iter < maxIter)
        {
            float smoothVal = float(iter);
            if (smoothFlag != 0u)
            {
                float dist = max(sqrt(distSq), 1e-12f);
                float ratio = log(dist) / (-9.21034037f);
                if (ratio > 1.0f)
                {
                    smoothVal = max(0.0f, float(iter) - log2(ratio));
                }
            }
            result = EncodeNewtonIteration(rootIndex, smoothVal);
        }
    }
    else if (fractalType == 0u)
    {
        float cx = xCoord;
        float cy = yCoord;
        float xm = cx - 0.25f;
        float y2 = cy * cy;
        float q = xm * xm + y2;
        bool useDem = (coloringMode == 5u);
        bool useInterior = (interiorMode != 0u);
        if (useInterior || !(q * (q + xm) <= 0.25f * y2 || ((cx + 1.0f) * (cx + 1.0f) + y2) <= 0.0625f))
        {
            float effBailout2 = (coloringMode == 1u) ? 1e6f : (useDem ? 65536.0f : 16.0f);
            float stripeSum = 0.0f, prevStripeSum = 0.0f, minDist = 1e30f;
            uint stripeCount = 0u;
            float dzr = 0.0f, dzi = 0.0f, prevDzr = 0.0f, prevDzi = 0.0f;
            int dzExp = 0;
            float intMinMod2 = 1e30f;
            uint atomPeriod = 0u;
            float superConvPhase = -1.0f;
            uint detectedPeriod = 0u;
            float zr = 0.0f, zi = 0.0f, zr2 = 0.0f, zi2 = 0.0f;
            float chkZr = 0.0f, chkZi = 0.0f;
            uint chkPeriod = 8u, stepsSince = 0u, iter = 0u;
            bool trapped = false;

            [loop]
            while (iter < maxIter)
            {
                float mod2 = zr2 + zi2;
                if (!IsFiniteF(mod2) || mod2 > effBailout2) break;
                if (useDem)
                {
                    StepDemComplexGpu(0u, false, zr, zi, dzr, dzi, prevDzr, prevDzi, dzExp);
                }
                zi = 2.0f * zr * zi + cy;
                zr = zr2 - zi2 + cx;
                zr2 = zr * zr;
                zi2 = zi * zi;
                ++iter;
                float nextMod2 = zr2 + zi2;
                if (coloringMode != 0u && !useDem)
                {
                    SampleOrbitColor(coloringMode, zr, zi, nextMod2, stripeSum, prevStripeSum, stripeCount, minDist);
                }
                if (useInterior)
                {
                    SampleInteriorGpu(interiorMode, iter, nextMod2, intMinMod2, atomPeriod, superConvPhase);
                }
                if (zr == chkZr && zi == chkZi)
                {
                    detectedPeriod = stepsSince + 1u;
                    trapped = true;
                    break;
                }
                if (++stepsSince == chkPeriod)
                {
                    chkZr = zr; chkZi = zi;
                    stepsSince = 0u;
                    if (chkPeriod < 1024u) chkPeriod <<= 1u;
                }
            }
            if (trapped || iter >= maxIter)
            {
                if (interiorMode == 1u)
                {
                    result = FinishInteriorAtomDomainGpu(atomPeriod);
                }
                else if (interiorMode == 2u)
                {
                    result = FinishInteriorMinOrbitGpu(intMinMod2);
                }
                else if (interiorMode == 3u)
                {
                    uint fallbackP = (detectedPeriod > 0u) ? min(detectedPeriod, 512u) : clamp(atomPeriod, 1u, 256u);
                    uint p = DetectShallowPrimitivePeriodGpu(0u, zr, zi, 0.0f, 0.0f, cx, cy, fallbackP);
                    float logMult = ComputeShallowCycleLogMultGpu(0u, zr, zi, 0.0f, 0.0f, cx, cy, p);
                    result = FinishInteriorDistanceFromLogMultGpu(logMult);
                }
            }
            else
            {
                if (useDem)
                {
                    result = FinishDemGpu(0u, zr, zi, dzr, dzi, float4(0.0f, 0.0f, 0.0f, 0.0f), dzExp, logDemRefStep);
                }
                else if (coloringMode != 0u)
                {
                    result = FinishOrbitColor(coloringMode, smoothFlag, 0u, iter, zr2 + zi2, effBailout2, stripeSum, prevStripeSum, stripeCount, minDist);
                }
                else if (smoothFlag == 0u)
                {
                    result = float(iter);
                }
                else
                {
                    result = FinishSmoothEscape(0u, iter, zr, zi, 0.0f, 0.0f, cx, cy);
                }
            }
        }
    }
    else
    {
        float cx = xCoord;
        float cy = yCoord;
        bool useDem = (coloringMode == 5u);
        bool useInterior = (interiorMode != 0u);
        bool useJac = UsesRealJacobianForDemGpu(fractalType);
        float effBailout2 = (coloringMode == 1u) ? 1e6f : (useDem ? 65536.0f : 16.0f);
        float stripeSum = 0.0f, prevStripeSum = 0.0f, minDist = 1e30f;
        uint stripeCount = 0u;
        float dzr = (fractalType == 6u) ? 1.0f : 0.0f;
        float dzi = 0.0f, prevDzr = 0.0f, prevDzi = 0.0f;
        float4 jac = float4(0.0f, 0.0f, 0.0f, 0.0f);
        int dzExp = 0;
        float intMinMod2 = 1e30f;
        uint atomPeriod = 0u;
        float superConvPhase = -1.0f;
        uint detectedPeriod = 0u;
        float zr = (fractalType == 6u) ? cy : 0.0f;
        float zi = (fractalType == 6u) ? cx : 0.0f;
        float zr2 = zr * zr;
        float zi2 = zi * zi;
        float prevZr = 0.0f, prevZi = 0.0f;
        float chkZr = 0.0f, chkZi = 0.0f, chkPrevZr = 0.0f, chkPrevZi = 0.0f;
        uint chkPeriod = 8u, stepsSince = 0u, iter = 0u;
        bool trapped = false;

        [loop]
        while (iter < maxIter)
        {
            float mod2 = zr2 + zi2;
            if (!IsFiniteF(mod2) || mod2 > effBailout2) break;
            if (useDem)
            {
                if (useJac)
                {
                    StepDemJacobianGpu(fractalType, false, zr, zi, jac, dzExp);
                }
                else
                {
                    StepDemComplexGpu(fractalType, false, zr, zi, dzr, dzi, prevDzr, prevDzi, dzExp);
                }
            }
            if (fractalType == 1u)
            {
                zi = -2.0f * abs(zr * zi) + cy;
                zr = zr2 - zi2 + cx;
            }
            else if (fractalType == 2u)
            {
                zi = -2.0f * zr * zi + cy;
                zr = zr2 - zi2 + cx;
            }
            else if (fractalType == 3u)
            {
                zi = 2.0f * zr * zi + cy;
                zr = abs(zr2 - zi2) + cx;
            }
            else if (fractalType == 4u)
            {
                zi = -2.0f * abs(zr * zi) + cy;
                zr = abs(zr2 - zi2) + cx;
            }
            else if (fractalType == 5u)
            {
                float nextZr = zr * (zr2 - 3.0f * zi2) + cx;
                zi = zi * (3.0f * zr2 - zi2) + cy;
                zr = nextZr;
            }
            else
            {
                float nextZr = zr2 - zi2 + 0.5667f - 0.5f * prevZr;
                float nextZi = 2.0f * zr * zi - 0.5f * prevZi;
                prevZr = zr;
                prevZi = zi;
                zr = nextZr;
                zi = nextZi;
            }
            zr2 = zr * zr;
            zi2 = zi * zi;
            ++iter;
            float nextMod2 = zr2 + zi2;
            if (coloringMode != 0u && !useDem)
            {
                SampleOrbitColor(coloringMode, zr, zi, nextMod2, stripeSum, prevStripeSum, stripeCount, minDist);
            }
            if (useInterior)
            {
                SampleInteriorGpu(interiorMode, iter, nextMod2, intMinMod2, atomPeriod, superConvPhase);
            }
            if (zr == chkZr && zi == chkZi && (fractalType != 6u || (prevZr == chkPrevZr && prevZi == chkPrevZi)))
            {
                detectedPeriod = stepsSince + 1u;
                trapped = true;
                break;
            }
            if (++stepsSince == chkPeriod)
            {
                chkZr = zr; chkZi = zi;
                chkPrevZr = prevZr; chkPrevZi = prevZi;
                stepsSince = 0u;
                if (chkPeriod < 1024u) chkPeriod <<= 1u;
            }
        }

        if (trapped || iter >= maxIter)
        {
            if (interiorMode == 1u)
            {
                result = FinishInteriorAtomDomainGpu(atomPeriod);
            }
            else if (interiorMode == 2u)
            {
                result = FinishInteriorMinOrbitGpu(intMinMod2);
            }
            else if (interiorMode == 3u)
            {
                uint fallbackP = (detectedPeriod > 0u) ? min(detectedPeriod, 512u) : clamp(atomPeriod, 1u, 256u);
                uint p = DetectShallowPrimitivePeriodGpu(fractalType, zr, zi, prevZr, prevZi, cx, cy, fallbackP);
                float logMult = ComputeShallowCycleLogMultGpu(fractalType, zr, zi, prevZr, prevZi, cx, cy, p);
                result = FinishInteriorDistanceFromLogMultGpu(logMult);
            }
        }
        else
        {
            if (useDem)
            {
                result = FinishDemGpu(fractalType, zr, zi, dzr, dzi, jac, dzExp, logDemRefStep);
            }
            else if (coloringMode != 0u)
            {
                result = FinishOrbitColor(coloringMode, smoothFlag, fractalType, iter, zr2 + zi2, effBailout2, stripeSum, prevStripeSum, stripeCount, minDist);
            }
            else if (smoothFlag == 0u)
            {
                result = float(iter);
            }
            else
            {
                result = FinishSmoothEscape(fractalType, iter, zr, zi, prevZr, prevZi, cx, cy);
            }
        }
    }

    return result;
}

#endif // FRACTAL_SHALLOW_COMMON_HLSLI
