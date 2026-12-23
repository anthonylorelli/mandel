#ifndef FRACTAL_PHASE_CURVE_HLSLI
#define FRACTAL_PHASE_CURVE_HLSLI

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

// Three-zone single-float iteration buffer contract (synchronized with FractalConfig.h):
//   v >= 0.0f (finite)              : Escaped exterior (or converged Newton root)
//   -2.0f < v < 0.0f or non-finite  : Solid interior (canonically -1.0f -> flat interiorColor)
//   v <= -2.0f (finite)             : Colored interior carrying linear smooth phase (-v - 2.0f >= 0.0f)
static const float kInteriorPotentialOffset = 2.0f;

float EncodeInteriorPotentialGpu(float smoothPhase)
{
    float result = -1.0f;
    if (IsFiniteF(smoothPhase))
    {
        result = -(kInteriorPotentialOffset + clamp(smoothPhase, 0.0f, 1e6f));
    }
    return result;
}

bool IsColoredInteriorF(float encoded)
{
    return IsFiniteF(encoded) && encoded <= -kInteriorPotentialOffset;
}

bool IsSolidInteriorF(float encoded)
{
    return !IsFiniteF(encoded) || (encoded < 0.0f && encoded > -kInteriorPotentialOffset);
}

float DecodeInteriorPotentialGpu(float encoded)
{
    float result = -1.0f;
    if (IsColoredInteriorF(encoded))
    {
        result = max(0.0f, -encoded - kInteriorPotentialOffset);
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

float HeightFromIterDomainGpu(float value, uint fType, bool wantInterior)
{
    float result = -1.0f;
    if (wantInterior)
    {
        if (fType != 7u && IsColoredInteriorF(value))
        {
            result = DecodeInteriorPotentialGpu(value);
        }
    }
    else
    {
        result = HeightFromIterGpu(value, fType);
    }
    return result;
}

#endif // FRACTAL_PHASE_CURVE_HLSLI
