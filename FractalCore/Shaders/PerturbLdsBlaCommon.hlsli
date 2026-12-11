#ifndef FRACTAL_PERTURB_LDS_BLA_COMMON_HLSLI
#define FRACTAL_PERTURB_LDS_BLA_COMMON_HLSLI

#include "PerturbCommon.hlsli"
#include "WorkgroupCompact.hlsli"

#define LDS_ORBIT_SIZE 2048u

cbuffer Params : register(b0)
{
    uint width;
    uint height;
    uint maxIter;
    uint refLen;
    uint smoothFlag;
    uint blaNumLevels;
    uint rowOffset;
    uint subpixelTotal;
    float blaMaxRadius;
    float refCx;
    float refCy;
    float pad0;
    uint checkCardioid, outRowOffset, stageIterLimit, subRayOffset;
    uint skipX0, skipY0, skipX1, skipY1;
};

struct GpuBlaBlockF32
{
    float ar, ai;
    float br, bi;
    float radius;
    float pad0, pad1, pad2;
};

Buffer<float2> OrbitFast : register(t0);
Buffer<float> ColCoords : register(t1);
Buffer<float> RowCoords : register(t2);
StructuredBuffer<GpuBlaBlockF32> BlaBlocks : register(t3);
StructuredBuffer<uint2> BlaMeta : register(t4);
Buffer<uint> SubpixelIndices : register(t5);
Buffer<uint> SubpixelCountSrv : register(t7);
Buffer<uint> SubpixelPixels : register(t8);
RWStructuredBuffer<float> OutIters : register(u0);
RWStructuredBuffer<float> OutSubpixelsFlat : register(u1);
RWStructuredBuffer<GpuPerturbState> ActiveState : register(u2);
RWBuffer<uint> OutActiveIndices : register(u3);
RWBuffer<uint> OutActiveCount : register(u4);
RWStructuredBuffer<GpuPerturbCycleState> ActiveCycle : register(u5);

groupshared float2 s_orbit[LDS_ORBIT_SIZE];
groupshared uint s_groupCount;
groupshared uint s_groupBase;

uint LoadLdsOrbit512(uint gi)
{
    uint sharedLim = min(refLen + 1u, LDS_ORBIT_SIZE);
    for (uint i = gi; i < sharedLim; i += 512u)
        s_orbit[i] = OrbitFast[i];
    return sharedLim;
}

bool StepPerturbLdsBla(
    float dcx, float dcy, uint sharedLim, uint iterLimit,
    inout float dx, inout float dy, inout uint m, inout uint iter,
    inout float chkDx, inout float chkDy, inout uint rebasePeriod, inout uint rebasesSince,
    out float outResult)
{
    outResult = -1.0f;
    if (iter == 0u && checkCardioid != 0u && IsInMandelbrotCardioidOrBulbPerturb(refCx + dcx, refCy + dcy))
        return true;

    float escZx = 0.0f, escZy = 0.0f;
    bool escaped = false;
    uint ldsStop = min(refLen, LDS_ORBIT_SIZE);
    float blaBurstFloor = max(blaMaxRadius, 1e-15f);
    uint stopIter = min(iterLimit, maxIter);

    [loop]
    while (iter < stopIter)
    {
        float maxD = max(abs(dx), abs(dy));
        if (maxD >= blaBurstFloor && m > 0u && m < ldsStop)
        {
            uint endIter = iter + min(stopIter - iter, ldsStop - m);
            [loop]
            while (iter < endIter)
            {
                float2 r = s_orbit[m];
                float zx = r.x + dx;
                float zy = r.y + dy;
                float mod2 = zx * zx + zy * zy;
                float dz2 = dx * dx + dy * dy;
                if (!IsFiniteF(mod2) || mod2 > 16.0f || mod2 < dz2 || dz2 < 1e-30f) break;
                float sx = r.x + zx;
                float sy = r.y + zy;
                float nextDx = sx * dx - sy * dy + dcx;
                dy = sx * dy + sy * dx + dcy;
                dx = nextDx;
                ++m;
                ++iter;
            }
            if (iter >= stopIter) break;
            maxD = max(abs(dx), abs(dy));
        }

        float2 r = (m < sharedLim) ? s_orbit[m] : OrbitFast[m];
        float rx = r.x, ry = r.y;
        float zx = rx + dx;
        float zy = ry + dy;
        float mod2 = zx * zx + zy * zy;
        if (!IsFiniteF(mod2) || mod2 > 16.0f) { escZx = zx; escZy = zy; escaped = true; break; }

        bool doRebase = (m == refLen);
        if (!doRebase && m > 0u && ShouldRebaseScaled(rx, ry, dx, dy))
        {
            doRebase = true;
        }
        if (doRebase)
        {
            dx = zx; dy = zy; m = 0u; rx = 0.0f; ry = 0.0f;
            maxD = max(abs(dx), abs(dy));
            if (dx == chkDx && dy == chkDy)
            {
                iter = maxIter;
                return true;
            }
            if (++rebasesSince >= rebasePeriod)
            {
                chkDx = dx; chkDy = dy;
                rebasesSince = 0u;
                if (rebasePeriod < 256u) rebasePeriod <<= 1u;
            }
        }

        if (m >= 1u && (maxIter - iter) >= 4u && ((m - 1u) & 3u) == 0u && m + 4u <= refLen && maxD < blaMaxRadius)
        {
            uint start = m - 1u;
            uint aligned = (start != 0u) ? firstbitlow(start) : 30u;
            uint top = min(aligned, blaNumLevels - 1u);
            uint skipped = 0u;
            for (int lv = int(top); lv >= 2; --lv)
            {
                uint len = 1u << uint(lv);
                if (len > (maxIter - iter) || m + len > refLen) continue;
                uint2 meta = BlaMeta[lv];
                uint idx = start >> uint(lv);
                if (idx >= meta.y) continue;
                GpuBlaBlockF32 blk = BlaBlocks[meta.x + idx];
                if (!(maxD * 1.41421356f < blk.radius)) continue;
                float nx = (blk.ar * dx - blk.ai * dy) + (blk.br * dcx - blk.bi * dcy);
                float ny = (blk.ar * dy + blk.ai * dx) + (blk.br * dcy + blk.bi * dcx);
                if (!IsFiniteF(nx) || !IsFiniteF(ny)) continue;
                dx = nx; dy = ny;
                skipped = len;
                break;
            }
            if (skipped != 0u)
            {
                m += skipped;
                iter += skipped;
                continue;
            }
        }

        float sx = rx + zx;
        float sy = ry + zy;
        float nextDx = sx * dx - sy * dy + dcx;
        dy = sx * dy + sy * dx + dcy;
        dx = nextDx;
        ++m;
        ++iter;
    }

    if (!escaped)
    {
        if (iter >= maxIter) return true;
        return false;
    }

    if (smoothFlag == 0u)
    {
        outResult = float(iter);
        return true;
    }

    outResult = FinishMandelbrotSmoothEscape(iter, escZx, escZy, refCx + dcx, refCy + dcy);
    return true;
}

float EvalPerturbLdsBla(float dcx, float dcy, uint sharedLim)
{
    float dx = 0.0f, dy = 0.0f;
    uint m = 0u, iter = 0u;
    float chkDx = 1e30f, chkDy = 1e30f;
    uint rebasePeriod = 4u, rebasesSince = 0u;
    float res = -1.0f;
    StepPerturbLdsBla(dcx, dcy, sharedLim, maxIter, dx, dy, m, iter, chkDx, chkDy, rebasePeriod, rebasesSince, res);
    return res;
}

#endif // FRACTAL_PERTURB_LDS_BLA_COMMON_HLSLI
