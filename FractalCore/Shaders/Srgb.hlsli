#ifndef FRACTAL_SRGB_HLSLI
#define FRACTAL_SRGB_HLSLI

float SrgbByteToLinear(uint byteVal)
{
    float v = float(byteVal) * (1.0f / 255.0f);
    return (v <= 0.04045f) ? (v * (1.0f / 12.92f)) : pow(max((v + 0.055f) * (1.0f / 1.055f), 0.0f), 2.4f);
}

uint LinearToSrgbByte(float lin)
{
    float v = floor(clamp(lin * 4096.0f + 0.5f, 0.0f, 4096.0f)) * (1.0f / 4096.0f);
    float s = (v <= 0.0031308f) ? (12.92f * v) : (1.055f * pow(max(v, 0.0f), 1.0f / 2.4f) - 0.055f);
    return uint(clamp(s * 255.0f + 0.5f, 0.0f, 255.0f));
}

float3 DecodeBgraLinear(uint c)
{
    return float3(
        SrgbByteToLinear(c & 255u),
        SrgbByteToLinear((c >> 8) & 255u),
        SrgbByteToLinear((c >> 16) & 255u));
}

#endif // FRACTAL_SRGB_HLSLI
