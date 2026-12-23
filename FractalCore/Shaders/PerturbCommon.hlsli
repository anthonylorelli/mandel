#ifndef FRACTAL_PERTURB_COMMON_HLSLI
#define FRACTAL_PERTURB_COMMON_HLSLI

#include "PhaseCurve.hlsli"

struct GpuPerturbState
{
    float x, y;
    int exp;
    uint m;
    uint iter;
};

struct GpuPerturbCycleState
{
    float chkX, chkY;
    int chkExp;
    uint periodAndSince;
};

float DiffAbsF(float A, float a)
{
    float sum = A + a;
    if ((A >= 0.0f && sum >= 0.0f) || (A < 0.0f && sum < 0.0f))
        return (A >= 0.0f) ? a : -a;
    return abs(sum) - abs(A);
}

bool ShouldRebaseScaled(float rx, float ry, float dx, float dy)
{
    float maxD = max(abs(dx), abs(dy));
    if (!(maxD > 0.0f) || max(abs(rx), abs(ry)) >= 3.0f * maxD)
        return false;
    float s = (maxD < 1e-15f) ? 1.0842022e19f : 1.0f;
    float szx = rx * s + dx * s;
    float szy = ry * s + dy * s;
    float sdx = dx * s;
    float sdy = dy * s;
    return (szx * szx + szy * szy) < (sdx * sdx + sdy * sdy);
}

// Conservative FP32 Mandelbrot main cardioid / period-2 bulb interior shortcut
// (margin -2e-6f prevents false interior hits near the boundary under FP32 rounding).
bool IsInMandelbrotCardioidOrBulbPerturb(float cx, float cy)
{
    float xm = cx - 0.25f;
    float y2 = cy * cy;
    float q = xm * xm + y2;
    return (q * (q + xm) <= 0.25f * y2 - 2e-6f) ||
           (((cx + 1.0f) * (cx + 1.0f) + y2) <= 0.0625f - 2e-6f);
}

float FinishMandelbrotSmoothEscape(uint iter, float zr, float zi, float cxApprox, float cyApprox)
{
    float zr2 = zr * zr;
    float zi2 = zi * zi;
    uint sIter = iter;

    [loop]
    for (uint extra = 0u; extra < 3u && IsFiniteF(zr2 + zi2) && (zr2 + zi2) < 1e18f; ++extra)
    {
        zi = 2.0f * zr * zi + cyApprox;
        zr = zr2 - zi2 + cxApprox;
        zr2 = zr * zr;
        zi2 = zi * zi;
        ++sIter;
    }

    float m2 = zr2 + zi2;
    if (!IsFiniteF(m2) || m2 <= 1.0f) return float(sIter);
    float logZn = log(m2) * 0.5f;
    if (!IsFiniteF(logZn) || logZn <= 0.0f) return float(sIter);
    float nu = float(sIter) + 1.0f - log2(logZn);
    return IsFiniteF(nu) ? max(0.0f, nu) : float(sIter);
}

float FinishPerturbSmooth(uint fType, uint iter, float zr, float zi, float cxApprox, float cyApprox)
{
    float zr2 = zr * zr;
    float zi2 = zi * zi;
    uint sIter = iter;

    [loop]
    for (uint extra = 0u; extra < 3u && IsFiniteF(zr2 + zi2) && (zr2 + zi2) < 1e18f; ++extra)
    {
        if (fType == 0u)
        {
            zi = 2.0f * zr * zi + cyApprox;
            zr = zr2 - zi2 + cxApprox;
        }
        else if (fType == 1u)
        {
            zi = -2.0f * abs(zr * zi) + cyApprox;
            zr = zr2 - zi2 + cxApprox;
        }
        else if (fType == 2u)
        {
            zi = -2.0f * zr * zi + cyApprox;
            zr = zr2 - zi2 + cxApprox;
        }
        else
        {
            zi = -2.0f * abs(zr * zi) + cyApprox;
            zr = abs(zr2 - zi2) + cxApprox;
        }
        zr2 = zr * zr;
        zi2 = zi * zi;
        ++sIter;
    }

    float m2 = zr2 + zi2;
    if (!IsFiniteF(m2) || m2 <= 1.0f) return float(sIter);
    float logZn = log(m2) * 0.5f;
    if (!IsFiniteF(logZn) || logZn <= 0.0f) return float(sIter);
    float nu = float(sIter) + 1.0f - log2(logZn);
    return IsFiniteF(nu) ? max(0.0f, nu) : float(sIter);
}

#endif // FRACTAL_PERTURB_COMMON_HLSLI
