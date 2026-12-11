#include "MoviePostCommon.hlsli"
#include "PhaseCurve.hlsli"

StructuredBuffer<float> InIters : register(t0);

RWBuffer<uint> OutSubpixelIndices : register(u0);
RWStructuredBuffer<GpuPixelSubInfo> OutPixelSubInfo : register(u1);
RWBuffer<uint> OutSubCounter : register(u2);

groupshared uint s_groupCount;
groupshared uint s_groupBase;

[numthreads(16, 16, 1)]
void main(uint3 tid : SV_DispatchThreadID, uint gi : SV_GroupIndex)
{
    if (gi == 0u) s_groupCount = 0u;
    GroupMemoryBarrierWithGroupSync();

    bool inBounds = (tid.x < width && tid.y < visibleRows);
    bool skipped = (tid.x >= skipX0 && tid.x < skipX1 && tid.y >= skipY0 && tid.y < skipY1);
    bool valid = inBounds && !skipped;
    float weight = 0.0f;
    uint fullIdx = 0u;

    if (valid)
    {
        uint y = tid.y + topHalo;
        uint x = tid.x;
        fullIdx = y * width + x;
        float center = InIters[fullIdx];
        uint x0 = (x > 0u) ? (x - 1u) : 0u;
        uint x1 = min(width - 1u, x + 1u);
        uint y0 = (y > 0u) ? (y - 1u) : 0u;
        uint y1 = min(bandHeight - 1u, y + 1u);

        if (IsSolidInteriorF(center))
        {
            bool boundary = false;
            [loop]
            for (uint ny = y0; ny <= y1 && !boundary; ++ny)
            {
                uint rowBase = ny * width;
                [loop]
                for (uint nx = x0; nx <= x1; ++nx)
                {
                    float nVal = InIters[rowBase + nx];
                    if (!IsSolidInteriorF(nVal)) { boundary = true; break; }
                }
            }
            weight = boundary ? 1.0f : 0.0f;
        }
        else if (IsColoredInteriorF(center))
        {
            float variation = 0.0f;
            bool boundary = false;
            float a = DecodeInteriorPotentialGpu(center);
            [loop]
            for (uint ny = y0; ny <= y1; ++ny)
            {
                uint rowBase = ny * width;
                [loop]
                for (uint nx = x0; nx <= x1; ++nx)
                {
                    if (nx == x && ny == y) continue;
                    float neighbor = InIters[rowBase + nx];
                    if (!IsColoredInteriorF(neighbor)) { boundary = true; continue; }
                    if (smoothFlag == 0u && center != neighbor) { boundary = true; }
                    float b = DecodeInteriorPotentialGpu(neighbor);
                    variation = max(variation, abs(a - b) / (1.0f + 0.15f * min(a, b)));
                }
            }
            float freqScale = max(frequency, 1.0f);
            float varMin = (keyframeOversampled != 0u) ? max(0.015f, 0.12f / freqScale) : 0.015f;
            float varSpan = (keyframeOversampled != 0u) ? max(0.065f, 0.18f / freqScale) : 0.065f;
            float t = saturate((variation - varMin) / varSpan);
            weight = boundary ? 1.0f : (t * t * (3.0f - 2.0f * t));
        }
        else
        {
            float variation = 0.0f;
            bool boundary = false;
            float a = (fractalType == 7u) ? DecodeNewtonSteps(center) : center;
            [loop]
            for (uint ny = y0; ny <= y1; ++ny)
            {
                uint rowBase = ny * width;
                [loop]
                for (uint nx = x0; nx <= x1; ++nx)
                {
                    if (nx == x && ny == y) continue;
                    float neighbor = InIters[rowBase + nx];
                    if (!IsFiniteF(neighbor) || neighbor < 0.0f) { boundary = true; continue; }
                    bool sameBasin = (fractalType != 7u) || (NewtonBasin(center) == NewtonBasin(neighbor));
                    if (!sameBasin || (smoothFlag == 0u && center != neighbor))
                    {
                        boundary = true;
                    }
                    float b = (fractalType == 7u) ? DecodeNewtonSteps(neighbor) : neighbor;
                    variation = max(variation, abs(a - b) / (10.0f + min(a, b)));
                }
            }
            float freqScale = max(frequency, 1.0f);
            float varMin = (keyframeOversampled != 0u) ? max(0.015f, 0.12f / freqScale) : 0.015f;
            float varSpan = (keyframeOversampled != 0u) ? max(0.065f, 0.18f / freqScale) : 0.065f;
            float t = saturate((variation - varMin) / varSpan);
            weight = boundary ? 1.0f : (t * t * (3.0f - 2.0f * t));
        }
    }

    uint localOffset = 0u;
    if (valid && weight > 0.0f)
    {
        InterlockedAdd(s_groupCount, 1u, localOffset);
    }
    GroupMemoryBarrierWithGroupSync();

    if (gi == 0u && s_groupCount > 0u)
    {
        InterlockedAdd(OutSubCounter[0], s_groupCount, s_groupBase);
    }
    GroupMemoryBarrierWithGroupSync();

    if (inBounds)
    {
        GpuPixelSubInfo info;
        if (valid && weight > 0.0f)
        {
            uint slot = s_groupBase + localOffset;
            OutSubpixelIndices[slot] = fullIdx;
            info.slot = slot;
            info.weight = weight;
        }
        else
        {
            info.slot = 0xFFFFFFFFu;
            info.weight = 0.0f;
        }
        OutPixelSubInfo[tid.y * width + tid.x] = info;
    }
}
