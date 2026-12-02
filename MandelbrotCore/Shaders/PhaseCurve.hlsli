#ifndef MANDEL_PHASE_CURVE_HLSLI
#define MANDEL_PHASE_CURVE_HLSLI

// Shared logarithmic palette-phase curve constants (must stay synchronized with PaletteSettings.h).
static const float kPhaseLogScale    = 1.6f;
static const float kPhaseInvLogScale = 0.625f; // 1.0 / 1.6
static const float kPhaseKnee        = 10.0f;
static const float kPhaseInvKnee     = 0.1f;   // 1.0 / 10.0

// Bit-exact IEEE-754 finiteness check (immune to non-strict FXC folding and X3577 warnings).
bool IsFiniteF(float x)
{
    return (asuint(x) & 0x7F800000u) != 0x7F800000u;
}

float EncodeNewtonIteration(int root, float iter)
{
    float clamped = IsFiniteF(iter) ? max(0.0f, iter) : 0.0f;
    uint bits = asuint(clamped + 1.0f);
    uint basin = uint(clamp(root, 0, 2));
    return asfloat((bits & ~3u) | basin);
}

int NewtonBasin(float encoded)
{
    int result = -1;
    if (IsFiniteF(encoded) && encoded >= 0.0f)
    {
        uint basin = asuint(encoded) & 3u;
        result = int(min(basin, 2u));
    }
    return result;
}

float DecodeNewtonSteps(float encoded)
{
    float result = -1.0f;
    if (IsFiniteF(encoded) && encoded >= 0.0f)
    {
        uint bits = asuint(encoded);
        result = max(0.0f, asfloat(bits & ~3u) - 1.0f);
    }
    return result;
}

float HeightFromIterGpu(float value, uint fType)
{
    float result = -1.0f;
    if (IsFiniteF(value) && value >= 0.0f)
    {
        float iter = (fType == 7u) ? DecodeNewtonSteps(value) : value;
        result = kPhaseLogScale * log(1.0f + iter * kPhaseInvKnee);
    }
    return result;
}

#endif // MANDEL_PHASE_CURVE_HLSLI
