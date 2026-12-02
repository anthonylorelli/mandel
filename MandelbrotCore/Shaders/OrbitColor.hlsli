#ifndef MANDEL_ORBIT_COLOR_HLSLI
#define MANDEL_ORBIT_COLOR_HLSLI

#include "PhaseCurve.hlsli"

float EncodeTrapPotential(float smoothPhase)
{
    float clamped = clamp(smoothPhase, 0.0f, 12.0f);
    return kPhaseKnee * (exp(clamped * kPhaseInvLogScale) - 1.0f);
}

void SampleOrbitColor(
    uint mode,
    float zr, float zi, float mod2,
    inout float stripeSum, inout float prevStripeSum, inout uint stripeCount, inout float minDist)
{
    if (mode == 1u)
    {
        prevStripeSum = stripeSum;
        float angle = (zr == 0.0f && zi == 0.0f) ? 0.0f : atan2(zi, zr);
        stripeSum += 0.5f + 0.5f * sin(3.0f * angle);
        ++stripeCount;
    }
    else if (mode == 2u)
    {
        minDist = min(minDist, mod2);
    }
    else if (mode == 3u)
    {
        minDist = min(minDist, min(abs(zr), abs(zi)));
    }
    else if (mode == 4u)
    {
        minDist = min(minDist, abs(sqrt(max(mod2, 0.0f)) - 1.0f));
    }
}

float FinishOrbitColor(
    uint mode, uint smoothEnabled, uint fType, uint iter, float escapeMod2, float effBailout2,
    float stripeSum, float prevStripeSum, uint stripeCount, float minDist)
{
    float result = 0.0f;
    if (mode == 1u)
    {
        if (stripeCount > 0u)
        {
            float curAvg = stripeSum / float(stripeCount);
            float avg = curAvg;
            float t = 1.0f;
            if (smoothEnabled != 0u && stripeCount >= 2u && IsFiniteF(escapeMod2) && escapeMod2 > 1.0f && effBailout2 > 1.0f)
            {
                float logZn = 0.5f * log(escapeMod2);
                float logR = 0.5f * log(effBailout2);
                if (IsFiniteF(logZn) && logZn > 0.0f && logR > 0.0f)
                {
                    float invLnDeg = (fType == 5u) ? 0.9102392266f : 1.4426950409f;
                    t = saturate(1.0f - log(max(logZn / logR, 1e-12f)) * invLnDeg);
                    float prevAvg = prevStripeSum / float(stripeCount - 1u);
                    avg = lerp(prevAvg, curAvg, t);
                }
            }
            float contIter = max(0.0f, float(iter - 1u) + t);
            float smoothPhase = avg * 2.4f + 0.18f * log(1.0f + kPhaseInvKnee * contIter);
            result = EncodeTrapPotential(smoothPhase);
        }
    }
    else if (minDist < 1e29f)
    {
        float d = (mode == 2u) ? sqrt(max(minDist, 0.0f)) : minDist;
        float smoothPhase = 0.9f * log(1.0f + 1.0f / max(d, 1e-4f));
        result = EncodeTrapPotential(smoothPhase);
    }
    return result;
}

#endif // MANDEL_ORBIT_COLOR_HLSLI
