#ifndef FRACTAL_ORBIT_COLOR_HLSLI
#define FRACTAL_ORBIT_COLOR_HLSLI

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

float SoftplusF(float u)
{
    float result = 0.0f;
    if (!IsFiniteF(u))
    {
        result = (u > 0.0f) ? 20.0f : 0.0f;
    }
    else if (u > 20.0f)
    {
        result = u;
    }
    else if (u > -20.0f)
    {
        result = log(1.0f + exp(u));
    }
    return result;
}

bool UsesRealJacobianForDemGpu(uint fType)
{
    return (fType == 1u || fType == 2u || fType == 3u || fType == 4u);
}

void StepDemComplexGpu(
    uint fType, bool isJulia, float zr, float zi,
    inout float dzr, inout float dzi, inout float prevDzr, inout float prevDzi, inout int dzExp)
{
    if (fType == 6u)
    {
        float nextDzr = 2.0f * (zr * dzr - zi * dzi) - 0.5f * prevDzr;
        float nextDzi = 2.0f * (zr * dzi + zi * dzr) - 0.5f * prevDzi;
        prevDzr = dzr;
        prevDzi = dzi;
        dzr = nextDzr;
        dzi = nextDzi;
        float peak = max(max(abs(dzr), abs(dzi)), max(abs(prevDzr), abs(prevDzi)));
        if (peak > 1e16f)
        {
            float kDown = 2.3283064365386963e-10f; // 2^-32
            dzr *= kDown; dzi *= kDown;
            prevDzr *= kDown; prevDzi *= kDown;
            dzExp += 32;
        }
        else if (dzExp >= 32 && peak > 0.0f && peak < 1e-12f)
        {
            float kUp = 4294967296.0f; // 2^+32
            dzr *= kUp; dzi *= kUp;
            prevDzr *= kUp; prevDzi *= kUp;
            dzExp -= 32;
        }
    }
    else
    {
        float nextDzr = 0.0f;
        float nextDzi = 0.0f;
        if (fType == 5u)
        {
            float z2r = 3.0f * (zr * zr - zi * zi);
            float z2i = 6.0f * zr * zi;
            nextDzr = z2r * dzr - z2i * dzi;
            nextDzi = z2r * dzi + z2i * dzr;
        }
        else
        {
            nextDzr = 2.0f * (zr * dzr - zi * dzi);
            nextDzi = 2.0f * (zr * dzi + zi * dzr);
        }
        if (!isJulia)
        {
            if (dzExp == 0)
            {
                nextDzr += 1.0f;
            }
            else if (nextDzr == 0.0f && nextDzi == 0.0f)
            {
                nextDzr = 1.0f;
                dzExp = 0;
            }
            else if (dzExp <= 120)
            {
                nextDzr += exp2(-float(dzExp));
            }
        }
        dzr = nextDzr;
        dzi = nextDzi;
        float peak = max(abs(dzr), abs(dzi));
        if (peak > 1e16f)
        {
            float kDown = 2.3283064365386963e-10f; // 2^-32
            dzr *= kDown;
            dzi *= kDown;
            dzExp += 32;
        }
        else if ((isJulia || dzExp >= 32) && dzExp > -1000000 && peak > 0.0f && peak < 1e-12f)
        {
            float kUp = 4294967296.0f; // 2^+32
            dzr *= kUp;
            dzi *= kUp;
            dzExp -= 32;
        }
    }
}

void StepDemJacobianGpu(uint fType, bool isJulia, float zr, float zi, inout float4 jac, inout int dzExp)
{
    float a = 2.0f * zr;
    float b = -2.0f * zi;
    float c = 0.0f;
    float d = 0.0f;
    if (fType == 1u)
    {
        float sxy = (zr * zi >= 0.0f) ? 1.0f : -1.0f;
        c = -2.0f * sxy * zi;
        d = -2.0f * sxy * zr;
    }
    else if (fType == 2u)
    {
        c = -2.0f * zi;
        d = -2.0f * zr;
    }
    else if (fType == 3u)
    {
        float sr = (zr * zr - zi * zi >= 0.0f) ? 1.0f : -1.0f;
        a *= sr;
        b *= sr;
        c = 2.0f * zi;
        d = 2.0f * zr;
    }
    else
    {
        float sr = (zr * zr - zi * zi >= 0.0f) ? 1.0f : -1.0f;
        float sxy = (zr * zi >= 0.0f) ? 1.0f : -1.0f;
        a *= sr;
        b *= sr;
        c = -2.0f * sxy * zi;
        d = -2.0f * sxy * zr;
    }

    float nxx = a * jac.x + b * jac.z;
    float nxy = a * jac.y + b * jac.w;
    float nyx = c * jac.x + d * jac.z;
    float nyy = c * jac.y + d * jac.w;
    if (!isJulia)
    {
        if (dzExp == 0)
        {
            nxx += 1.0f;
            nyy += 1.0f;
        }
        else if (nxx == 0.0f && nxy == 0.0f && nyx == 0.0f && nyy == 0.0f)
        {
            nxx = 1.0f;
            nyy = 1.0f;
            dzExp = 0;
        }
        else if (dzExp <= 120)
        {
            float invScale = exp2(-float(dzExp));
            nxx += invScale;
            nyy += invScale;
        }
    }
    jac = float4(nxx, nxy, nyx, nyy);
    float peak = max(max(abs(nxx), abs(nxy)), max(abs(nyx), abs(nyy)));
    if (peak > 1e16f)
    {
        jac *= 2.3283064365386963e-10f; // 2^-32
        dzExp += 32;
    }
    else if ((isJulia || dzExp >= 32) && dzExp > -1000000 && peak > 0.0f && peak < 1e-12f)
    {
        jac *= 4294967296.0f; // 2^+32
        dzExp -= 32;
    }
}

float ComputeLogDerivNormGpu(uint fType, float dzr, float dzi, float4 jac, int dzExp)
{
    float result = -1e20f;
    const float kLn2 = 0.6931471805599453f;
    if (UsesRealJacobianForDemGpu(fType))
    {
        float frob2 = 0.5f * dot(jac, jac);
        if (IsFiniteF(frob2) && frob2 > 0.0f)
        {
            result = 0.5f * log(frob2) + float(dzExp) * kLn2;
        }
    }
    else
    {
        float dz2 = dzr * dzr + dzi * dzi;
        if (IsFiniteF(dz2) && dz2 > 0.0f)
        {
            result = 0.5f * log(dz2) + float(dzExp) * kLn2;
        }
    }
    return result;
}

float FinishDemGpu(uint fType, float escZr, float escZi, float dzr, float dzi, float4 jac, int dzExp, float logDemRefStep)
{
    float result = EncodeTrapPotential(12.0f);
    const float kLn2 = 0.6931471805599453f;
    const float kLn8 = 2.0794415416798359f;
    float mod2 = escZr * escZr + escZi * escZi;
    if (IsFiniteF(mod2) && mod2 > 1.0f)
    {
        float logAbsZ = 0.5f * log(mod2);
        if (IsFiniteF(logAbsZ) && logAbsZ > 0.0f)
        {
            float logLogAbsZ = log(logAbsZ);
            float logD = 0.0f;
            bool valid = false;
            if (UsesRealJacobianForDemGpu(fType))
            {
                float gx = jac.x * escZr + jac.z * escZi;
                float gy = jac.y * escZr + jac.w * escZi;
                float grad2 = gx * gx + gy * gy;
                float frob2 = 0.5f * dot(jac, jac);
                float effGrad2 = max(grad2, 0.0625f * frob2 * mod2);
                if (IsFiniteF(effGrad2) && effGrad2 > 0.0f)
                {
                    float logGrad = 0.5f * log(effGrad2) + float(dzExp) * kLn2;
                    logD = 2.0f * logAbsZ + logLogAbsZ - logGrad;
                    valid = IsFiniteF(logD);
                }
            }
            else
            {
                float dz2 = dzr * dzr + dzi * dzi;
                if (IsFiniteF(dz2) && dz2 > 0.0f)
                {
                    float logDz = 0.5f * log(dz2) + float(dzExp) * kLn2;
                    logD = logAbsZ + logLogAbsZ - logDz;
                    valid = IsFiniteF(logD);
                }
            }
            if (valid)
            {
                float u = kLn8 - (logD - logDemRefStep);
                result = EncodeTrapPotential(0.85f * SoftplusF(u));
            }
        }
    }
    return result;
}

void SampleInteriorGpu(
    uint interiorMode, uint iter, float mod2,
    inout float intMinMod2, inout uint atomPeriod, inout float superConvPhase)
{
    if (interiorMode != 0u && IsFiniteF(mod2))
    {
        if (mod2 < intMinMod2)
        {
            if (intMinMod2 > 1e-10f)
            {
                atomPeriod = iter;
            }
            intMinMod2 = mod2;
        }
        if (interiorMode == 3u && superConvPhase < 0.0f && mod2 < 1e-8f)
        {
            float dist = max(sqrt(max(mod2, 0.0f)), 1e-30f);
            float ratio = log(dist) / (-9.21034037f);
            float frac = (ratio > 1.0f) ? log2(ratio) : 0.0f;
            superConvPhase = max(0.0f, float(iter) - frac);
        }
    }
}

float FinishInteriorAtomDomainGpu(uint atomPeriod)
{
    uint p = max(1u, atomPeriod);
    return EncodeInteriorPotentialGpu(1.2f * log(1.0f + float(p)));
}

float FinishInteriorMinOrbitGpu(float intMinMod2)
{
    float result = EncodeInteriorPotentialGpu(0.0f);
    if (intMinMod2 < 1e29f)
    {
        float d = max(sqrt(max(intMinMod2, 0.0f)), 1e-30f);
        result = EncodeInteriorPotentialGpu(0.65f * SoftplusF(-log(d)));
    }
    return result;
}

float FinishInteriorDistanceFromLogMultGpu(float logMult)
{
    float result = EncodeInteriorPotentialGpu(0.0f);
    if (IsFiniteF(logMult))
    {
        float clampedLog = clamp(logMult, -70.0f, 0.0f);
        float mu = clamp(exp(clampedLog), 0.0f, 1.0f - 1e-4f);
        result = EncodeInteriorPotentialGpu(0.9f * log(1.0f + 1.0f / (1.0f - mu)));
    }
    return result;
}

float FinishJuliaInteriorDistanceGpu(
    uint stepsTaken, uint cyclePeriod, float logMult, float logDz, float superConvPhase)
{
    float result = EncodeInteriorPotentialGpu(0.0f);
    if (superConvPhase >= 0.0f && (!IsFiniteF(logMult) || logMult < -15.0f))
    {
        result = EncodeInteriorPotentialGpu(0.55f * superConvPhase);
    }
    else
    {
        uint p = max(1u, cyclePeriod);
        float logMuPerStep = (IsFiniteF(logMult) && logMult < -1e-4f) ? (logMult / float(p)) : 0.0f;
        float logPhiDeriv = (logMuPerStep < 0.0f) ? (logDz - float(stepsTaken) * logMuPerStep) : logDz;
        if (IsFiniteF(logPhiDeriv))
        {
            result = EncodeInteriorPotentialGpu(0.65f * SoftplusF(logPhiDeriv + 1.5f));
        }
    }
    return result;
}

#endif // FRACTAL_ORBIT_COLOR_HLSLI
