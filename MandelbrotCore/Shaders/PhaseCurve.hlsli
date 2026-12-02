#ifndef MANDEL_PHASE_CURVE_HLSLI
#define MANDEL_PHASE_CURVE_HLSLI

// Shared logarithmic palette-phase curve constants (must stay synchronized with PaletteSettings.h).
static const float kPhaseLogScale    = 1.6f;
static const float kPhaseInvLogScale = 0.625f; // 1.0 / 1.6
static const float kPhaseKnee        = 10.0f;
static const float kPhaseInvKnee     = 0.1f;   // 1.0 / 10.0

float EncodeNewtonIteration(int root, float iter)
{
    float clamped = isfinite(iter) ? max(0.0f, iter) : 0.0f;
    uint bits = asuint(clamped + 1.0f);
    uint basin = uint(clamp(root, 0, 2));
    return asfloat((bits & ~3u) | basin);
}

int NewtonBasin(float encoded)
{
    if (encoded < 0.0f) return -1;
    uint basin = asuint(encoded) & 3u;
    return int(min(basin, 2u));
}

float DecodeNewtonSteps(float encoded)
{
    if (encoded < 0.0f) return -1.0f;
    uint bits = asuint(encoded);
    return max(0.0f, asfloat(bits & ~3u) - 1.0f);
}

float HeightFromIterGpu(float value, uint fType)
{
    if (value < 0.0f) return -1.0f;
    float iter = (fType == 7u) ? DecodeNewtonSteps(value) : value;
    return kPhaseLogScale * log(1.0f + iter * kPhaseInvKnee);
}

#endif // MANDEL_PHASE_CURVE_HLSLI
