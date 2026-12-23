#ifndef FRACTAL_MOVIE_POST_COMMON_HLSLI
#define FRACTAL_MOVIE_POST_COMMON_HLSLI

struct GpuPixelSubInfo
{
    uint slot;
    float weight;
};

#ifdef FRACTAL_USE_SHUTTER_CB
cbuffer ShutterParams : register(b0)
{
    uint width;
    uint height;
    uint tapCount;
    uint pad0;
    float4 taps[7];
};
#else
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
#endif

#endif // FRACTAL_MOVIE_POST_COMMON_HLSLI
