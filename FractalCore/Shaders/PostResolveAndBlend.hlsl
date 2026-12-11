#include "MoviePostCommon.hlsli"
#include "PhaseCurve.hlsli"
#include "Srgb.hlsli"

StructuredBuffer<float> InIters : register(t0);
StructuredBuffer<GpuPixelSubInfo> InPixelSubInfo : register(t1);
StructuredBuffer<float> InSubpixelsFlat : register(t2);
Buffer<uint> PaletteLut : register(t3);
Buffer<float> HistCdf : register(t4);

RWStructuredBuffer<uint> OutAccumPixels : register(u0);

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
    float raw = (!IsFiniteF(iterVal) || iterVal <= 0.0f) ? 0.0f : (kPhaseLogScale * log(1.0f + iterVal * kPhaseInvKnee));
    float result = raw * frequency;
    [branch]
    if (histEnabled != 0u)
    {
        result = LookupHistCdf(raw) * histCycles * frequency;
    }
    return result;
}

float MapInteriorPhaseGpu(float encoded)
{
    float p = DecodeInteriorPotentialGpu(encoded) * frequency;
    return IsFiniteF(p) ? p : 0.0f;
}

float SampleHeightGpu(int sx, int sy, float fallbackH, bool wantInterior)
{
    uint cx = uint(clamp(sx, 0, int(width) - 1));
    uint cy = uint(clamp(sy, 0, int(bandHeight) - 1));
    float h = HeightFromIterDomainGpu(InIters[cy * width + cx], fractalType, wantInterior);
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
    uint result = 0u;
    if (deltaU <= 0.04f)
    {
        result = SamplePaletteLut(uCenter);
    }
    else
    {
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
        result = 0xFF000000u |
            (uint(clamp(r + 0.5f, 0.0f, 255.0f)) << 16) |
            (uint(clamp(g + 0.5f, 0.0f, 255.0f)) << 8) |
            uint(clamp(b + 0.5f, 0.0f, 255.0f));
    }
    return result;
}

uint ColorIterationGpu(float value)
{
    uint result = interiorColor;
    if (fractalType != 7u && IsColoredInteriorF(value))
    {
        result = SamplePaletteLut(MapInteriorPhaseGpu(value) + phaseOffset);
    }
    else if (IsFiniteF(value) && value >= 0.0f)
    {
        if (fractalType == 7u)
        {
            int root = NewtonBasin(value);
            float iter = DecodeNewtonSteps(value);
            float rootBase = float(uint(max(root, 0)) % 3u) * (1.0f / 3.0f);
            float compressedIter = 12.0f * log(1.0f + iter * (1.0f / 12.0f));
            float rawRing = compressedIter * 0.06f * frequency + phaseOffset;
            [branch]
            if (histEnabled != 0u)
            {
                rawRing = LookupHistCdf(compressedIter) * frequency + phaseOffset;
            }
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
            result = color;
        }
        else
        {
            result = SamplePaletteLut(MapIterToPhase(value) + phaseOffset);
        }
    }
    return result;
}

[numthreads(16, 16, 1)]
void main(uint3 tid : SV_DispatchThreadID)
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
    bool centerEscaped = IsFiniteF(centerIter) && centerIter >= 0.0f;
    bool centerColoredInt = (fractalType != 7u) && IsColoredInteriorF(centerIter);
    uint centerColor;
    if (filterPaletteFlag != 0u && fractalType != 7u && (centerEscaped || centerColoredInt))
    {
        float basePhase = centerColoredInt ? MapInteriorPhaseGpu(centerIter) : MapIterToPhase(centerIter);
        float deltaU = 0.0f;
        float rIter = (tid.x + 1u < width) ? InIters[fullIdx + 1u] : -1.0f;
        if (centerColoredInt ? IsColoredInteriorF(rIter) : (IsFiniteF(rIter) && rIter >= 0.0f))
        {
            float rPhase = centerColoredInt ? MapInteriorPhaseGpu(rIter) : MapIterToPhase(rIter);
            deltaU = max(deltaU, abs(rPhase - basePhase));
        }
        else if (tid.x > 0u)
        {
            float lIter = InIters[fullIdx - 1u];
            if (centerColoredInt ? IsColoredInteriorF(lIter) : (IsFiniteF(lIter) && lIter >= 0.0f))
            {
                float lPhase = centerColoredInt ? MapInteriorPhaseGpu(lIter) : MapIterToPhase(lIter);
                deltaU = max(deltaU, abs(basePhase - lPhase));
            }
        }
        uint nyRow = (yRow + 1u < bandHeight) ? (yRow + 1u) : ((yRow > 0u) ? (yRow - 1u) : yRow);
        if (nyRow != yRow)
        {
            float vIter = InIters[nyRow * width + tid.x];
            if (centerColoredInt ? IsColoredInteriorF(vIter) : (IsFiniteF(vIter) && vIter >= 0.0f))
            {
                float vPhase = centerColoredInt ? MapInteriorPhaseGpu(vIter) : MapIterToPhase(vIter);
                deltaU = max(deltaU, abs(vPhase - basePhase));
            }
        }
        centerColor = ColorAtPhaseGpu(basePhase, deltaU);
    }
    else
    {
        centerColor = ColorIterationGpu(centerIter);
    }

    uint resolvedColor = centerColor;
    float safeLightStrength = IsFiniteF(lightStrength) ? clamp(lightStrength, 0.0f, 2.5f) : 0.0f;
    bool lightWantInterior = (!centerEscaped && centerColoredInt);
    float lightCenterH = (safeLightStrength > 0.0f)
        ? HeightFromIterDomainGpu(centerIter, fractalType, lightWantInterior)
        : -1.0f;
    float lightLitFrac = (centerEscaped || centerColoredInt) ? 1.0f : 0.0f;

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
        [unroll]
        for (uint s = 0u; s < 4u; ++s)
        {
            if (!IsFiniteF(sIter[s])) sIter[s] = -1.0f;
        }
        float weight = min(info.weight, 1.0f);

        bool allSolid = (fractalType == 7u)
            ? (sIter[0] < 0.0f && sIter[1] < 0.0f && sIter[2] < 0.0f && sIter[3] < 0.0f)
            : (IsSolidInteriorF(sIter[0]) && IsSolidInteriorF(sIter[1]) &&
               IsSolidInteriorF(sIter[2]) && IsSolidInteriorF(sIter[3]));

        if (allSolid && (centerColor == interiorColor || weight >= 1.0f))
        {
            resolvedColor = interiorColor;
            lightLitFrac = (!(centerEscaped || centerColoredInt) || weight >= 1.0f) ? 0.0f : (1.0f - weight);
        }
        else
        {
            if (safeLightStrength > 0.0f)
            {
                float extHSum = 0.0f;
                uint escapedCount = 0u;
                float intHSum = 0.0f;
                uint coloredIntCount = 0u;
                [unroll]
                for (uint s = 0u; s < 4u; ++s)
                {
                    if (sIter[s] >= 0.0f)
                    {
                        extHSum += HeightFromIterGpu(sIter[s], fractalType);
                        ++escapedCount;
                    }
                    else if (fractalType != 7u && IsColoredInteriorF(sIter[s]))
                    {
                        intHSum += DecodeInteriorPotentialGpu(sIter[s]);
                        ++coloredIntCount;
                    }
                }
                if (centerEscaped)
                {
                    if (escapedCount > 0u || weight < 1.0f)
                    {
                        lightWantInterior = false;
                        lightLitFrac = (1.0f - weight) + (float(escapedCount) * 0.25f) * weight;
                    }
                    else if (coloredIntCount > 0u)
                    {
                        lightWantInterior = true;
                        lightCenterH = intHSum / float(coloredIntCount);
                        lightLitFrac = (float(coloredIntCount) * 0.25f) * weight;
                    }
                    else
                    {
                        lightLitFrac = 0.0f;
                    }
                }
                else if (centerColoredInt)
                {
                    if (coloredIntCount > 0u || weight < 1.0f)
                    {
                        lightWantInterior = true;
                        lightLitFrac = (1.0f - weight) + (float(coloredIntCount) * 0.25f) * weight;
                    }
                    else if (escapedCount > 0u)
                    {
                        lightWantInterior = false;
                        lightCenterH = extHSum / float(escapedCount);
                        lightLitFrac = (float(escapedCount) * 0.25f) * weight;
                    }
                    else
                    {
                        lightLitFrac = 0.0f;
                    }
                }
                else
                {
                    if (escapedCount > 0u)
                    {
                        lightWantInterior = false;
                        lightCenterH = extHSum / float(escapedCount);
                        lightLitFrac = (float(escapedCount) * 0.25f) * weight;
                    }
                    else if (coloredIntCount > 0u)
                    {
                        lightWantInterior = true;
                        lightCenterH = intHSum / float(coloredIntCount);
                        lightLitFrac = (float(coloredIntCount) * 0.25f) * weight;
                    }
                }
            }

            float phases[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            uint domains[4] = { 0u, 0u, 0u, 0u }; // 0 = solid, 1 = escaped, 2 = colored interior
            if (fractalType != 7u)
            {
                [unroll]
                for (uint s = 0u; s < 4u; ++s)
                {
                    if (sIter[s] >= 0.0f)
                    {
                        domains[s] = 1u;
                        phases[s] = MapIterToPhase(sIter[s]);
                    }
                    else if (IsColoredInteriorF(sIter[s]))
                    {
                        domains[s] = 2u;
                        phases[s] = MapInteriorPhaseGpu(sIter[s]);
                    }
                }
            }

            uint colors[4];
            [unroll]
            for (uint s = 0u; s < 4u; ++s)
            {
                if (fractalType != 7u && domains[s] != 0u)
                {
                    float deltaU = 0.0f;
                    uint n0 = s ^ 1u;
                    uint n1 = s ^ 2u;
                    if (domains[n0] == domains[s]) deltaU = max(deltaU, abs(phases[s] - phases[n0]));
                    if (domains[n1] == domains[s]) deltaU = max(deltaU, abs(phases[s] - phases[n1]));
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

    if (safeLightStrength > 0.0f && lightLitFrac > 0.0f && lightCenterH >= 0.0f)
    {
        int x = int(tid.x);
        int y = int(yRow);
        float hTL = SampleHeightGpu(x - 1, y - 1, lightCenterH, lightWantInterior);
        float hT  = SampleHeightGpu(x,     y - 1, lightCenterH, lightWantInterior);
        float hTR = SampleHeightGpu(x + 1, y - 1, lightCenterH, lightWantInterior);
        float hL  = SampleHeightGpu(x - 1, y,     lightCenterH, lightWantInterior);
        float hR  = SampleHeightGpu(x + 1, y,     lightCenterH, lightWantInterior);
        float hBL = SampleHeightGpu(x - 1, y + 1, lightCenterH, lightWantInterior);
        float hB  = SampleHeightGpu(x,     y + 1, lightCenterH, lightWantInterior);
        float hBR = SampleHeightGpu(x + 1, y + 1, lightCenterH, lightWantInterior);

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
        float spec = (p14 * p14) * 0.38f * slopeMask * lightLitFrac;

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
