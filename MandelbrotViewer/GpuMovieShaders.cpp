#include "GpuFractalShaders.h"

namespace Mandelbrot::detail
{
    namespace
    {
        // Shader 5: GPU Boundary Detection + 16x16 Tile Compaction + Indirect Dispatch Argument Builder.
        constexpr const char* kPostDetectShaderSrc = R"(
cbuffer PostParams : register(b0)
{
    uint width;
    uint bandHeight;
    uint visibleRows;
    uint topHalo;
    uint destRowOffset;
    uint fractalType;
    uint smoothFlag;
    uint invertFlag;
    float frequency;
    float phaseOffset;
    uint interiorColor;
    uint avgRgb;
    uint subGroupThreads;
    uint subRayOffset, subRayLimit, keyframeOversampled;
    uint skipX0, skipY0, skipX1, skipY1;
    float lightDirX, lightDirY, lightDirZ, lightStrength;
    float histMin, histInvSpan;
    uint histEnabled;
    float histCycles;
    uint filterPaletteFlag, pad0, pad1, pad2;
};

struct GpuPixelSubInfo
{
    uint slot;
    float weight;
};

StructuredBuffer<float> InIters : register(t0);
Buffer<uint> InSubCounter : register(t5);

RWBuffer<uint> OutSubpixelIndices : register(u0);
RWStructuredBuffer<GpuPixelSubInfo> OutPixelSubInfo : register(u1);
RWBuffer<uint> OutSubCounter : register(u2);

groupshared uint s_groupCount;
groupshared uint s_groupBase;
)" MANDEL_HLSL_NEWTON_HELPERS R"(
[numthreads(16, 16, 1)]
void CSDetectBoundaries(uint3 tid : SV_DispatchThreadID, uint gi : SV_GroupIndex)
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

        if (center < 0.0f)
        {
            bool boundary = false;
            [loop]
            for (uint ny = y0; ny <= y1 && !boundary; ++ny)
            {
                uint rowBase = ny * width;
                [loop]
                for (uint nx = x0; nx <= x1; ++nx)
                {
                    if (InIters[rowBase + nx] >= 0.0f) { boundary = true; break; }
                }
            }
            weight = boundary ? 1.0f : 0.0f;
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
                    if (neighbor < 0.0f) { boundary = true; continue; }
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

[numthreads(1, 1, 1)]
void CSBuildIndirectArgs(uint3 tid : SV_DispatchThreadID)
{
    uint totalRays = InSubCounter[0] * 4u;
    uint rem = (totalRays > subRayOffset) ? (totalRays - subRayOffset) : 0u;
    uint subTotal = (subRayLimit > 0u) ? min(rem, subRayLimit) : rem;
    uint groups = (subTotal > 0u) ? ((subTotal + subGroupThreads - 1u) / subGroupThreads) : 0u;
    OutSubpixelIndices[0] = (groups > 32768u) ? 32768u : groups;
    OutSubpixelIndices[1] = (groups > 32768u) ? ((groups + 32767u) / 32768u) : 1u;
    OutSubpixelIndices[2] = 1u;
}

[numthreads(1, 1, 1)]
void CSBuildActiveIndirectArgs(uint3 tid : SV_DispatchThreadID)
{
    uint activeTotal = InSubCounter[0];
    uint groups = (activeTotal > 0u) ? ((activeTotal + subGroupThreads - 1u) / subGroupThreads) : 0u;
    OutSubpixelIndices[0] = (groups > 32768u) ? 32768u : groups;
    OutSubpixelIndices[1] = (groups > 32768u) ? ((groups + 32767u) / 32768u) : 1u;
    OutSubpixelIndices[2] = 1u;
}
)";

#define MANDEL_HLSL_SRGB_HELPERS \
"\nfloat SrgbByteToLinear(uint byteVal)\n" \
"{\n" \
"    float v = float(byteVal) * (1.0f / 255.0f);\n" \
"    return (v <= 0.04045f) ? (v * (1.0f / 12.92f)) : pow((v + 0.055f) * (1.0f / 1.055f), 2.4f);\n" \
"}\n\n" \
"uint LinearToSrgbByte(float lin)\n" \
"{\n" \
"    float v = floor(clamp(lin * 4096.0f + 0.5f, 0.0f, 4096.0f)) * (1.0f / 4096.0f);\n" \
"    float s = (v <= 0.0031308f) ? (12.92f * v) : (1.055f * pow(max(v, 0.0f), 1.0f / 2.4f) - 0.055f);\n" \
"    return uint(clamp(s * 255.0f + 0.5f, 0.0f, 255.0f));\n" \
"}\n"

        // Shader 6: Fused GPU 4x Supersampled Palette Coloring.
        constexpr const char* kPostResolveShaderSrc = R"(
cbuffer PostParams : register(b0)
{
    uint width;
    uint bandHeight;
    uint visibleRows;
    uint topHalo;
    uint destRowOffset;
    uint fractalType;
    uint smoothFlag;
    uint invertFlag;
    float frequency;
    float phaseOffset;
    uint interiorColor;
    uint avgRgb;
    uint subGroupThreads;
    uint subRayOffset, subRayLimit, keyframeOversampled;
    uint skipX0, skipY0, skipX1, skipY1;
    float lightDirX, lightDirY, lightDirZ, lightStrength;
    float histMin, histInvSpan;
    uint histEnabled;
    float histCycles;
    uint filterPaletteFlag, pad0, pad1, pad2;
};

struct GpuPixelSubInfo
{
    uint slot;
    float weight;
};

StructuredBuffer<float> InIters : register(t0);
StructuredBuffer<GpuPixelSubInfo> InPixelSubInfo : register(t1);
StructuredBuffer<float> InSubpixelsFlat : register(t2);
Buffer<uint> PaletteLut : register(t3);
Buffer<float> HistCdf : register(t4);

RWStructuredBuffer<uint> OutAccumPixels : register(u0);
)" MANDEL_HLSL_NEWTON_HELPERS R"(
float LookupHistCdf(float rawVal)
{
    float norm = saturate((rawVal - histMin) * histInvSpan);
    float pos = norm * 1024.0f;
    uint idx = min(1023u, uint(pos));
    float frac = pos - float(idx);
    return lerp(HistCdf[idx], HistCdf[idx + 1u], frac);
}

float MapIterToPhase(float iterVal)
{
    float raw = (iterVal <= 0.0f) ? 0.0f : (1.6f * log(1.0f + iterVal * 0.1f));
    if (histEnabled != 0u)
    {
        return LookupHistCdf(raw) * histCycles * frequency;
    }
    return raw * frequency;
}

float HeightFromIterGpu(float value)
{
    if (value < 0.0f) return -1.0f;
    float iter = (fractalType == 7u) ? DecodeNewtonSteps(value) : value;
    return 1.6f * log(1.0f + iter * 0.1f);
}

float SampleHeightGpu(int sx, int sy, float fallbackH)
{
    uint cx = uint(clamp(sx, 0, int(width) - 1));
    uint cy = uint(clamp(sy, 0, int(bandHeight) - 1));
    float h = HeightFromIterGpu(InIters[cy * width + cx]);
    return (h >= 0.0f) ? h : fallbackH;
}

uint SamplePaletteLut(float phase)
{
    float u = phase - floor(phase);
    if (u >= 1.0f) u = 0.0f;
    if (invertFlag != 0u) u = 1.0f - u;
    return PaletteLut[uint(u * 4095.0f) & 4095u];
}

uint ColorAtPhaseGpu(float basePhase, float deltaU)
{
    float uCenter = basePhase + phaseOffset;
    if (deltaU <= 0.04f) return SamplePaletteLut(uCenter);
    float span = min(deltaU, 1.0f);
    uint c0 = SamplePaletteLut(uCenter - 0.375f * span);
    uint c1 = SamplePaletteLut(uCenter - 0.125f * span);
    uint c2 = SamplePaletteLut(uCenter + 0.125f * span);
    uint c3 = SamplePaletteLut(uCenter + 0.375f * span);
    float r = float(((c0 >> 16) & 255u) + ((c1 >> 16) & 255u) + ((c2 >> 16) & 255u) + ((c3 >> 16) & 255u)) * 0.25f;
    float g = float(((c0 >> 8) & 255u)  + ((c1 >> 8) & 255u)  + ((c2 >> 8) & 255u)  + ((c3 >> 8) & 255u))  * 0.25f;
    float b = float((c0 & 255u)         + (c1 & 255u)         + (c2 & 255u)         + (c3 & 255u))         * 0.25f;
    if (deltaU > 0.20f)
    {
        float damp = clamp(deltaU - 0.20f, 0.0f, 0.72f);
        float avgR = float((avgRgb >> 16) & 255u);
        float avgG = float((avgRgb >> 8) & 255u);
        float avgB = float(avgRgb & 255u);
        r = r * (1.0f - damp) + avgR * damp;
        g = g * (1.0f - damp) + avgG * damp;
        b = b * (1.0f - damp) + avgB * damp;
    }
    return 0xFF000000u |
        (uint(clamp(r + 0.5f, 0.0f, 255.0f)) << 16) |
        (uint(clamp(g + 0.5f, 0.0f, 255.0f)) << 8) |
        uint(clamp(b + 0.5f, 0.0f, 255.0f));
}

uint ColorIterationGpu(float value)
{
    if (value < 0.0f) return interiorColor;
    if (fractalType == 7u)
    {
        int root = NewtonBasin(value);
        float iter = DecodeNewtonSteps(value);
        float rootBase = float(root % 3) * (1.0f / 3.0f);
        float compressedIter = 12.0f * log(1.0f + iter * (1.0f / 12.0f));
        float rawRing = (histEnabled != 0u)
            ? (LookupHistCdf(compressedIter) * frequency + phaseOffset)
            : (compressedIter * 0.06f * frequency + phaseOffset);
        float ring = rawRing - floor(rawRing);
        if (ring >= 1.0f) ring = 0.0f;
        float u = rootBase + ring * (1.0f / 3.0f);
        if (u >= 1.0f) u -= 1.0f;
        if (invertFlag != 0u) u = 1.0f - u;
        uint color = PaletteLut[uint(u * 4095.0f) & 4095u];
        float shading = max(0.35f, 1.0f / (1.0f + 0.025f * compressedIter));
        if (shading < 0.99f)
        {
            uint a = (color >> 24) & 255u;
            uint r = uint(float((color >> 16) & 255u) * shading);
            uint g = uint(float((color >> 8) & 255u) * shading);
            uint b = uint(float(color & 255u) * shading);
            color = (a << 24) | (r << 16) | (g << 8) | b;
        }
        return color;
    }
    return SamplePaletteLut(MapIterToPhase(value) + phaseOffset);
}
)" MANDEL_HLSL_SRGB_HELPERS R"(
[numthreads(16, 16, 1)]
void CSResolveAndBlend(uint3 tid : SV_DispatchThreadID)
{
    if (tid.x >= width || tid.y >= visibleRows) return;

    uint dstIdx = (destRowOffset + tid.y) * width + tid.x;
    if (tid.x >= skipX0 && tid.x < skipX1 && tid.y >= skipY0 && tid.y < skipY1)
    {
        OutAccumPixels[dstIdx] = 0u;
        return;
    }

    uint yRow = tid.y + topHalo;
    uint fullIdx = yRow * width + tid.x;
    float centerIter = InIters[fullIdx];
    uint centerColor;
    if (filterPaletteFlag != 0u && fractalType != 7u && centerIter >= 0.0f)
    {
        float basePhase = MapIterToPhase(centerIter);
        float deltaU = 0.0f;
        float rIter = (tid.x + 1u < width) ? InIters[fullIdx + 1u] : -1.0f;
        if (rIter >= 0.0f)
        {
            deltaU = max(deltaU, abs(MapIterToPhase(rIter) - basePhase));
        }
        else if (tid.x > 0u)
        {
            float lIter = InIters[fullIdx - 1u];
            if (lIter >= 0.0f) deltaU = max(deltaU, abs(basePhase - MapIterToPhase(lIter)));
        }
        uint nyRow = (yRow + 1u < bandHeight) ? (yRow + 1u) : ((yRow > 0u) ? (yRow - 1u) : yRow);
        if (nyRow != yRow)
        {
            float vIter = InIters[nyRow * width + tid.x];
            if (vIter >= 0.0f) deltaU = max(deltaU, abs(MapIterToPhase(vIter) - basePhase));
        }
        centerColor = ColorAtPhaseGpu(basePhase, deltaU);
    }
    else
    {
        centerColor = ColorIterationGpu(centerIter);
    }

    uint resolvedColor = centerColor;
    float safeLightStrength = isfinite(lightStrength) ? clamp(lightStrength, 0.0f, 2.5f) : 0.0f;
    float lightCenterH = (safeLightStrength > 0.0f) ? HeightFromIterGpu(centerIter) : -1.0f;
    float lightEscapedFrac = (centerIter >= 0.0f) ? 1.0f : 0.0f;

    GpuPixelSubInfo info = InPixelSubInfo[tid.y * width + tid.x];
    if (info.slot != 0xFFFFFFFFu && info.weight > 0.0f)
    {
        uint baseIdx = info.slot * 4u;
        float sIter[4] = {
            InSubpixelsFlat[baseIdx + 0u],
            InSubpixelsFlat[baseIdx + 1u],
            InSubpixelsFlat[baseIdx + 2u],
            InSubpixelsFlat[baseIdx + 3u]
        };
        float weight = min(info.weight, 1.0f);

        if (sIter[0] < 0.0f && sIter[1] < 0.0f && sIter[2] < 0.0f && sIter[3] < 0.0f &&
            (centerColor == interiorColor || weight >= 1.0f))
        {
            resolvedColor = interiorColor;
            lightEscapedFrac = (centerIter < 0.0f || weight >= 1.0f) ? 0.0f : (1.0f - weight);
        }
        else
        {
            if (safeLightStrength > 0.0f)
            {
                float hSum = 0.0f;
                uint escapedCount = 0u;
                [unroll]
                for (uint s = 0u; s < 4u; ++s)
                {
                    if (sIter[s] >= 0.0f)
                    {
                        if (centerIter < 0.0f) hSum += HeightFromIterGpu(sIter[s]);
                        ++escapedCount;
                    }
                }
                if (centerIter < 0.0f)
                {
                    if (escapedCount > 0u)
                    {
                        lightCenterH = hSum / float(escapedCount);
                        lightEscapedFrac = (float(escapedCount) * 0.25f) * weight;
                    }
                }
                else
                {
                    lightEscapedFrac = (escapedCount == 0u && weight >= 1.0f)
                        ? 0.0f
                        : ((1.0f - weight) + (float(escapedCount) * 0.25f) * weight);
                }
            }

            float phases[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            if (fractalType != 7u)
            {
                [unroll]
                for (uint s = 0u; s < 4u; ++s)
                    if (sIter[s] >= 0.0f)
                        phases[s] = MapIterToPhase(sIter[s]);
            }

            uint colors[4];
            [unroll]
            for (uint s = 0u; s < 4u; ++s)
            {
                if (fractalType != 7u && sIter[s] >= 0.0f)
                {
                    float deltaU = 0.0f;
                    uint n0 = s ^ 1u;
                    uint n1 = s ^ 2u;
                    if (sIter[n0] >= 0.0f) deltaU = max(deltaU, abs(phases[s] - phases[n0]));
                    if (sIter[n1] >= 0.0f) deltaU = max(deltaU, abs(phases[s] - phases[n1]));
                    colors[s] = ColorAtPhaseGpu(phases[s], deltaU);
                }
                else
                {
                    colors[s] = ColorIterationGpu(sIter[s]);
                }
            }

            if (colors[0] == colors[1] && colors[0] == colors[2] && colors[0] == colors[3] &&
                (colors[0] == centerColor || weight >= 1.0f))
            {
                resolvedColor = colors[0];
            }
            else
            {
                uint outRgb = 0u;
                [unroll]
                for (uint ch = 0u; ch < 3u; ++ch)
                {
                    uint sh = ch * 8u;
                    float avg = (SrgbByteToLinear((colors[0] >> sh) & 255u) +
                                 SrgbByteToLinear((colors[1] >> sh) & 255u) +
                                 SrgbByteToLinear((colors[2] >> sh) & 255u) +
                                 SrgbByteToLinear((colors[3] >> sh) & 255u)) * 0.25f;
                    float lin = (weight >= 1.0f)
                        ? avg
                        : (avg * weight + SrgbByteToLinear((centerColor >> sh) & 255u) * (1.0f - weight));
                    outRgb |= LinearToSrgbByte(lin) << sh;
                }
                float alphaAvg = float((colors[0] >> 24) + (colors[1] >> 24) + (colors[2] >> 24) + (colors[3] >> 24)) * 0.25f;
                float alpha = (weight >= 1.0f)
                    ? alphaAvg
                    : (alphaAvg * weight + float(centerColor >> 24) * (1.0f - weight));
                resolvedColor = outRgb | (uint(alpha + 0.5f) << 24);
            }
        }
    }

    if (safeLightStrength > 0.0f && lightEscapedFrac > 0.0f)
    {
        int x = int(tid.x);
        int y = int(yRow);
        float hTL = SampleHeightGpu(x - 1, y - 1, lightCenterH);
        float hT  = SampleHeightGpu(x,     y - 1, lightCenterH);
        float hTR = SampleHeightGpu(x + 1, y - 1, lightCenterH);
        float hL  = SampleHeightGpu(x - 1, y,     lightCenterH);
        float hR  = SampleHeightGpu(x + 1, y,     lightCenterH);
        float hBL = SampleHeightGpu(x - 1, y + 1, lightCenterH);
        float hB  = SampleHeightGpu(x,     y + 1, lightCenterH);
        float hBR = SampleHeightGpu(x + 1, y + 1, lightCenterH);

        float gx = ((hTR + 2.0f * hR + hBR) - (hTL + 2.0f * hL + hBL)) * 0.125f;
        float gy = ((hBL + 2.0f * hB + hBR) - (hTL + 2.0f * hT + hTR)) * 0.125f;

        float reliefScale = safeLightStrength * 2.5f;
        float nx0 = -gx * reliefScale;
        float ny0 =  gy * reliefScale;
        float invLen = rsqrt(nx0 * nx0 + ny0 * ny0 + 1.0f);
        float nx = nx0 * invLen;
        float ny = ny0 * invLen;
        float nz = invLen;

        float3 hRaw = float3(lightDirX, lightDirY, lightDirZ + 1.0f);
        float hLenSq = dot(hRaw, hRaw);
        float3 halfVec = (hLenSq > 1e-12f) ? (hRaw * rsqrt(hLenSq)) : float3(0.0f, 0.0f, 1.0f);
        float ndotl = max(0.0f, nx * lightDirX + ny * lightDirY + nz * lightDirZ);
        float ndoth = max(0.0f, nx * halfVec.x + ny * halfVec.y + nz * halfVec.z);
        float slopeMask = min(1.0f, sqrt(nx * nx + ny * ny) * 2.5f);
        float shade = 0.30f + 0.85f * ndotl;
        float p2 = ndoth * ndoth;
        float p4 = p2 * p2;
        float p7 = p4 * p2 * ndoth;
        float p14 = p7 * p7;
        float spec = (p14 * p14) * 0.38f * slopeMask * lightEscapedFrac;

        float linB = SrgbByteToLinear(resolvedColor & 255u);
        float linG = SrgbByteToLinear((resolvedColor >> 8) & 255u);
        float linR = SrgbByteToLinear((resolvedColor >> 16) & 255u);

        float outB = clamp(linB * shade + spec * (0.75f + 0.25f * linB), 0.0f, 1.0f);
        float outG = clamp(linG * shade + spec * (0.75f + 0.25f * linG), 0.0f, 1.0f);
        float outR = clamp(linR * shade + spec * (0.75f + 0.25f * linR), 0.0f, 1.0f);

        resolvedColor = (resolvedColor & 0xFF000000u) |
            (LinearToSrgbByte(outR) << 16) |
            (LinearToSrgbByte(outG) << 8) |
            LinearToSrgbByte(outB);
    }

    OutAccumPixels[dstIdx] = resolvedColor;
}
)";

        // Shader 7: Analytical 180-degree camera-trajectory shutter motion blur in linear light.
        constexpr const char* kPostShutterShaderSrc = R"(
cbuffer ShutterParams : register(b0)
{
    uint width;
    uint height;
    uint tapCount;
    uint pad0;
    float4 taps[7];
};

StructuredBuffer<uint> InRawPixels : register(t0);
RWStructuredBuffer<uint> OutShutterPixels : register(u0);
)" MANDEL_HLSL_SRGB_HELPERS R"(
float3 DecodeBgraLinear(uint c)
{
    return float3(
        SrgbByteToLinear(c & 255u),
        SrgbByteToLinear((c >> 8) & 255u),
        SrgbByteToLinear((c >> 16) & 255u));
}

[numthreads(16, 16, 1)]
void CSShutterMotionBlur(uint3 tid : SV_DispatchThreadID)
{
    if (tid.x >= width || tid.y >= height) return;

    uint idx = tid.y * width + tid.x;
    uint centerColor = InRawPixels[idx];
    if (tapCount <= 1u)
    {
        OutShutterPixels[idx] = centerColor;
        return;
    }

    float halfW = float(width) * 0.5f;
    float halfH = float(height) * 0.5f;
    float relX = float(tid.x) + 0.5f - halfW;
    float relY = float(tid.y) + 0.5f - halfH;

    float4 firstTap = taps[0];
    float4 lastTap = taps[tapCount - 1u];
    float spanX = abs((lastTap.x - firstTap.x) + relX * (lastTap.z - firstTap.z));
    float spanY = abs((lastTap.y - firstTap.y) + relY * (lastTap.z - firstTap.z));
    if (max(spanX, spanY) < 0.125f)
    {
        OutShutterPixels[idx] = centerColor;
        return;
    }

    float maxPx = float(width - 1u);
    float maxPy = float(height - 1u);
    float3 sumLin = float3(0.0f, 0.0f, 0.0f);
    uint validCount = 0u;
    bool allEqualCenter = true;

    [loop]
    for (uint k = 0u; k < tapCount; ++k)
    {
        float4 tap = taps[k];
        float px = halfW + tap.x + relX * tap.z - 0.5f;
        float py = halfH + tap.y + relY * tap.z - 0.5f;
        if (px < 0.0f || px > maxPx || py < 0.0f || py > maxPy)
            continue;

        uint x0 = uint(px);
        uint y0 = uint(py);
        uint x1 = min(x0 + 1u, width - 1u);
        uint y1 = min(y0 + 1u, height - 1u);
        float fx = px - float(x0);
        float fy = py - float(y0);

        uint c00 = InRawPixels[y0 * width + x0];
        uint c10 = InRawPixels[y0 * width + x1];
        uint c01 = InRawPixels[y1 * width + x0];
        uint c11 = InRawPixels[y1 * width + x1];

        if (c00 == c10 && c00 == c01 && c00 == c11)
        {
            if (c00 != centerColor) allEqualCenter = false;
            sumLin += DecodeBgraLinear(c00);
        }
        else
        {
            allEqualCenter = false;
            float w00 = (1.0f - fx) * (1.0f - fy);
            float w10 = fx * (1.0f - fy);
            float w01 = (1.0f - fx) * fy;
            float w11 = fx * fy;
            sumLin += DecodeBgraLinear(c00) * w00
                    + DecodeBgraLinear(c10) * w10
                    + DecodeBgraLinear(c01) * w01
                    + DecodeBgraLinear(c11) * w11;
        }
        ++validCount;
    }

    if (validCount == 0u || allEqualCenter)
    {
        OutShutterPixels[idx] = centerColor;
        return;
    }

    float3 avgLin = sumLin * (1.0f / float(validCount));
    OutShutterPixels[idx] = 0xFF000000u
        | (LinearToSrgbByte(avgLin.z) << 16)
        | (LinearToSrgbByte(avgLin.y) << 8)
        | LinearToSrgbByte(avgLin.x);
}
)";
#undef MANDEL_HLSL_SRGB_HELPERS
    }

    const char* GetMovieDetectShaderSource() noexcept
    {
        return kPostDetectShaderSrc;
    }

    const char* GetMovieResolveShaderSource() noexcept
    {
        return kPostResolveShaderSrc;
    }

    const char* GetMovieShutterShaderSource() noexcept
    {
        return kPostShutterShaderSrc;
    }
}
