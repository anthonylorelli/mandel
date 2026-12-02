#ifndef MANDEL_SHALLOW_COMMON_HLSLI
#define MANDEL_SHALLOW_COMMON_HLSLI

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
    float pad0;
    uint outRowOffset, coloringMode, pad3, pad4;
    uint skipX0, skipY0, skipX1, skipY1;
};

Buffer<float> ColCoords : register(t0);
Buffer<float> RowCoords : register(t1);
Buffer<uint> SubpixelIndices : register(t4);
Buffer<uint> SubpixelCountSrv : register(t7);
RWStructuredBuffer<float> OutIters : register(u0);
RWStructuredBuffer<float> OutSubpixelsFlat : register(u1);

float FinishSmoothEscape(uint fType, uint iter, float zr, float zi, float prevZr, float prevZi, float cx, float cy)
{
    float zr2 = zr * zr;
    float zi2 = zi * zi;
    uint sIter = iter;
    float maxExtraMod2 = (fType == 5u) ? 1e11f : 1e18f;

    [loop]
    for (uint extra = 0u; extra < 3u && isfinite(zr2 + zi2) && (zr2 + zi2) < maxExtraMod2; ++extra)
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
    if (!isfinite(m2) || m2 <= 1.0f) return float(sIter);
    float logZn = log(m2) * 0.5f;
    if (!isfinite(logZn) || logZn <= 0.0f) return float(sIter);
    float nu = (fType == 5u)
        ? (float(sIter) + 1.0f - log(logZn) * 0.9102392266f)
        : (float(sIter) + 1.0f - log2(logZn));
    return isfinite(nu) ? max(0.0f, nu) : float(sIter);
}

float EvalShallowJulia(float xCoord, float yCoord)
{
    float result = -1.0f;
    float zr = xCoord;
    float zi = yCoord;
    float jcx = juliaCx;
    float jcy = juliaCy;
    if (!(jcx == 0.0f && jcy == 0.0f && (zr * zr + zi * zi) <= 1.0f))
    {
        float chkZr = zr, chkZi = zi;
        uint chkPeriod = 8u, stepsSince = 0u;
        float stripeSum = 0.0f, prevStripeSum = 0.0f, minDist = 1e30f;
        uint stripeCount = 0u;
        [loop]
        for (uint iter = 0u; iter < maxIter; ++iter)
        {
            float zr2 = zr * zr;
            float zi2 = zi * zi;
            float mod2 = zr2 + zi2;
            if (coloringMode != 0u && iter > 0u)
            {
                SampleOrbitColor(coloringMode, zr, zi, mod2, stripeSum, prevStripeSum, stripeCount, minDist);
            }
            if (((asuint(mod2) & 0x7F800000u) == 0x7F800000u) || mod2 > bailout2)
            {
                if (coloringMode != 0u)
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
            float nextR = zr2 - zi2 + jcx;
            zi = (fractalType == 1u) ? (-2.0f * abs(zr * zi) + jcy) : (2.0f * zr * zi + jcy);
            zr = nextR;
            if (zr == chkZr && zi == chkZi) break;
            if (++stepsSince == chkPeriod)
            {
                chkZr = zr; chkZi = zi; stepsSince = 0u;
                if (chkPeriod < 1024u) chkPeriod <<= 1u;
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
            if (((asuint(r2) & 0x7F800000u) == 0x7F800000u) || r2 < 1e-36f) break;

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
        if (!(q * (q + xm) <= 0.25f * y2 || ((cx + 1.0f) * (cx + 1.0f) + y2) <= 0.0625f))
        {
            float effBailout2 = (coloringMode == 1u) ? 1e6f : 16.0f;
            float stripeSum = 0.0f, prevStripeSum = 0.0f, minDist = 1e30f;
            uint stripeCount = 0u;
            float zr = 0.0f, zi = 0.0f, zr2 = 0.0f, zi2 = 0.0f;
            float chkZr = 0.0f, chkZi = 0.0f;
            uint chkPeriod = 8u, stepsSince = 0u, iter = 0u;
            bool trapped = false;

            [loop]
            while (iter < maxIter)
            {
                float mod2 = zr2 + zi2;
                if (((asuint(mod2) & 0x7F800000u) == 0x7F800000u) || mod2 > effBailout2) break;
                zi = 2.0f * zr * zi + cy;
                zr = zr2 - zi2 + cx;
                zr2 = zr * zr;
                zi2 = zi * zi;
                ++iter;
                if (coloringMode != 0u)
                {
                    SampleOrbitColor(coloringMode, zr, zi, zr2 + zi2, stripeSum, prevStripeSum, stripeCount, minDist);
                }
                if (zr == chkZr && zi == chkZi)
                {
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
            if (!trapped && iter < maxIter)
            {
                if (coloringMode != 0u)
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
        float effBailout2 = (coloringMode == 1u) ? 1e6f : 16.0f;
        float stripeSum = 0.0f, prevStripeSum = 0.0f, minDist = 1e30f;
        uint stripeCount = 0u;
        float zr = (fractalType == 6u) ? cy : 0.0f;
        float zi = (fractalType == 6u) ? cx : 0.0f;
        float zr2 = zr * zr;
        float zi2 = zi * zi;
        float prevZr = 0.0f, prevZi = 0.0f;
        float chkZr = 0.0f, chkZi = 0.0f, chkPrevZr = 0.0f, chkPrevZi = 0.0f;
        uint chkPeriod = 8u, stepsSince = 0u, iter = 0u;

        [loop]
        while (iter < maxIter)
        {
            float mod2 = zr2 + zi2;
            if (((asuint(mod2) & 0x7F800000u) == 0x7F800000u) || mod2 > effBailout2) break;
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
            if (coloringMode != 0u)
            {
                SampleOrbitColor(coloringMode, zr, zi, zr2 + zi2, stripeSum, prevStripeSum, stripeCount, minDist);
            }
            if (zr == chkZr && zi == chkZi && (fractalType != 6u || (prevZr == chkPrevZr && prevZi == chkPrevZi)))
            {
                iter = maxIter;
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

        if (iter < maxIter)
        {
            if (coloringMode != 0u)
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

#endif // MANDEL_SHALLOW_COMMON_HLSLI
