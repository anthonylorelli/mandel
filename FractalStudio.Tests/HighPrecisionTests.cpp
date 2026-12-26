#include "pch.h"
#include "TestHarness.h"
#include "HighPrecision.h"

using namespace Fractal;

TEST_CASE(HighPrecision, BigFloat_ArithmeticAndNoCancellation)
{
    // Verify basic arithmetic
    BigFloat a(1.5);
    BigFloat b(-2.25);
    ASSERT_NEAR(-0.75, (a + b).ToDouble(), 1e-12);
    ASSERT_NEAR(3.75, (a - b).ToDouble(), 1e-12);
    ASSERT_NEAR(-3.375, (a * b).ToDouble(), 1e-12);
    ASSERT_NEAR(2.25, a.Sqr().ToDouble(), 1e-12);
    ASSERT_NEAR(1.0 / 3.0, (BigFloat(1.0) / BigFloat(3.0)).ToDouble(), 1e-12);

    // Crucial test: adding a 1e-40 offset to -0.75 and subtracting -0.75 must preserve 1e-40 without cancellation!
    BigFloat base(-0.75);
    BigFloat tiny(1e-40);
    BigFloat sum = base + tiny;
    BigFloat deltaResult = sum - base;
    ASSERT_NEAR(1e-40, deltaResult.ToDouble(), 1e-52);

    // String round-trip
    BigFloat parsed("-0.743643887037158704752191506114774");
    ASSERT_NEAR(-0.7436438870371587, parsed.ToDouble(), 1e-15);
    std::string str = parsed.ToString(20);
    ASSERT_TRUE(str.find("-0.743643887037158") == 0);

    // Regression test for 64-bit limb product carry overflow when squaring values with large 32-bit limbs (> 2^31)
    const double testVal = -0.7436438870371587;
    const BigFloat bfVal(testVal);
    ASSERT_NEAR(testVal * testVal, bfVal.Sqr().ToDouble(), 1e-15);
    ASSERT_NEAR(testVal * testVal, (bfVal * bfVal).ToDouble(), 1e-15);
    ASSERT_NEAR(testVal * testVal, bfVal.Sqr(6).ToDouble(), 1e-15);
}

TEST_CASE(HighPrecision, BigFloat_TryParse_StringsAndScientific)
{
    BigFloat out;
    ASSERT_TRUE(BigFloat::TryParse(L" -0.743643887037158704752191506114774 ", out));
    ASSERT_NEAR(-0.7436438870371587, out.ToDouble(), 1e-15);
    // Verify high-precision decimal digits far beyond 53-bit double precision survived parsing.
    const std::string parsedStr = out.ToString(33);
    ASSERT_EQ(std::string("-0.743643887037158704752191506114774").substr(0, 32), parsedStr.substr(0, 32));

    ASSERT_TRUE(BigFloat::TryParse(L"+1.25e-4", out));
    ASSERT_NEAR(1.25e-4, out.ToDouble(), 1e-18);

    ASSERT_TRUE(BigFloat::TryParse("-2.5E+2", out));
    ASSERT_NEAR(-250.0, out.ToDouble(), 1e-12);

    // Leading decimal point and zero with large exponent parse cleanly.
    ASSERT_TRUE(BigFloat::TryParse(".5", out));
    ASSERT_NEAR(0.5, out.ToDouble(), 1e-15);
    ASSERT_TRUE(BigFloat::TryParse("0e50000", out));
    ASSERT_TRUE(out.IsZero());

    // Malformed strings are rejected cleanly.
    ASSERT_FALSE(BigFloat::TryParse(L"", out));
    ASSERT_FALSE(BigFloat::TryParse(L"   ", out));
    ASSERT_FALSE(BigFloat::TryParse(L"not_a_number", out));
    ASSERT_FALSE(BigFloat::TryParse(L"1.23e", out));
    ASSERT_FALSE(BigFloat::TryParse(L"1.23e+", out));
    ASSERT_FALSE(BigFloat::TryParse(L"1.2.3", out));
    ASSERT_FALSE(BigFloat::TryParse(L".e5", out));
    ASSERT_FALSE(BigFloat::TryParse(L"--1.5", out));
    ASSERT_FALSE(BigFloat::TryParse(L"1.5abc", out));
}

TEST_CASE(HighPrecision, BigFloat_EqualityOperator)
{
    BigFloat a("-0.743643887037158704752191506114774");
    BigFloat b("-0.743643887037158704752191506114774");
    BigFloat c("-0.743643887037158704752191506114775");
    BigFloat z1(0.0);
    BigFloat z2(-0.0);

    ASSERT_TRUE(a == b);
    ASSERT_FALSE(a != b);
    ASSERT_TRUE(a != c);
    ASSERT_TRUE(z1 == z2);
}

TEST_CASE(HighPrecision, BigFloat_64BitLimbSqrAndPrecision)
{
    // Verify 1024+ bits preserved even when limbs[0] == 1 (63 leading zero bits)
    const BigFloat one(1.0);
    const BigFloat tiny(1e-290);
    const BigFloat recovered = (one + tiny) - one;
    ASSERT_NEAR(1e-290, recovered.ToDouble(), 1e-302);

    // Verify Reciprocal reaches full 1024-bit accuracy
    const BigFloat inv7 = BigFloat(1.0) / BigFloat(7.0);
    ASSERT_LT(std::abs((inv7 * BigFloat(7.0) - one).ToDouble()), 1e-290);

    // Verify dedicated Sqr matches Mul bit-for-bit across all-ones 64-bit limbs and partial activeLimbs
    BigFloat allOnes;
    allOnes.isZero = false;
    allOnes.sign = true;
    allOnes.exp = 0;
    for (int w = 0; w < BigFloat::W; ++w) allOnes.limbs[w] = UINT64_MAX;
    for (int limbs : { 4, 6, 14, 24, 32 })
    {
        ASSERT_TRUE(allOnes.Sqr(limbs) == allOnes.Mul(allOnes, limbs));
    }

    // Verify activeLimbs-aware Add/Sub preserve multi-limb precision (not just 53-bit double precision)
    const BigFloat x("-1.749759145130366516130633058415226389506262666801809093836100185");
    const BigFloat y("0.000000003685137949292318500001859506262666801809093836100185");
    ASSERT_LT(((x + y) - x.Add(y, 14)).Abs().ToDouble(), 1e-110);
    ASSERT_LT(((x - y) - x.Sub(y, 14)).Abs().ToDouble(), 1e-110);
    ASSERT_LT((x.Add(y, 24).Sub(x, 24) - y).Abs().ToDouble(), 1e-150);

    // Multi-limb carry propagation across 64-bit word boundaries and borrow cancellation.
    const BigFloat bigOne = BigFloat::FromMantExp(1.0, 0);
    const BigFloat nearOne = bigOne - BigFloat::FromMantExp(1.0, -300);
    const BigFloat carrySum = nearOne + BigFloat::FromMantExp(1.0, -300);
    ASSERT_TRUE(carrySum == bigOne);
    const BigFloat borrowDiff = bigOne - nearOne;
    ASSERT_NEAR(std::ldexp(1.0, -300), borrowDiff.ToDouble(), std::ldexp(1.0, -340));
}

TEST_CASE(HighPrecision, BigFloat_ToStringAndTryParseEdgeCases)
{
    // Zero honors requested maxDecimals (including 0).
    const BigFloat zero(0.0);
    ASSERT_TRUE(zero.ToString(0) == "+0");
    ASSERT_TRUE(zero.ToString(4) == "+0.0000");
    ASSERT_TRUE(zero.ToString(12) == "+0.000000000000");

    // maxDecimals == 0 omits trailing decimal point.
    ASSERT_TRUE(BigFloat(42.75).ToString(0) == "+42");
    ASSERT_TRUE(BigFloat(-42.75).ToString(0) == "-42");

    // Values >= 2^64 (exp >= 2 in 64-bit limbs) format exact integer digits without UB.
    const BigFloat exactHuge = BigFloat(18446744073709551616.0) + BigFloat(0.5); // 2^64 + 0.5
    ASSERT_TRUE(exactHuge.ToString(2) == "+18446744073709551616.50");

    BigFloat parsedHuge;
    ASSERT_TRUE(BigFloat::TryParse("18446744073709551616.5", parsedHuge));
    ASSERT_TRUE(parsedHuge.ToString(0) == "+18446744073709551616");
    ASSERT_TRUE((parsedHuge - exactHuge).Abs().ToDouble() < 1e-100);

    BigFloat negHuge;
    ASSERT_TRUE(BigFloat::TryParse("-1000000000000000000000000.25", negHuge)); // -10^24 - 0.25
    ASSERT_TRUE(negHuge.ToString(0) == "-1000000000000000000000000");
    const BigFloat exactNegHuge = -(BigFloat("1000000000000000000000000") + BigFloat(0.25));
    ASSERT_TRUE(exactNegHuge.ToString(2) == "-1000000000000000000000000.25");
    ASSERT_TRUE((negHuge - exactNegHuge).Abs().ToDouble() < 1e-100);

    // Exponents beyond +/-308 are parsed accurately rather than silently clamped to 308.
    BigFloat tiny350, tiny308;
    ASSERT_TRUE(BigFloat::TryParse("1e-350", tiny350));
    ASSERT_TRUE(BigFloat::TryParse("1e-308", tiny308));
    ASSERT_FALSE(tiny350.isZero);
    ASSERT_TRUE(tiny350 != tiny308);
    // Verify binary exponent of 1e-350 (~ -1162.67) via ToFrexp.
    double tinyMant = 0.0;
    int64_t tinyExp = 0;
    tiny350.ToFrexp(tinyMant, tinyExp);
    ASSERT_GT(tinyMant, 0.5);
    ASSERT_LT(tinyMant, 1.0);
    ASSERT_EQ(int64_t(-1162), tinyExp);
    const BigFloat scaledBack = tiny350 * BigFloat("1e350");
    ASSERT_NEAR(1.0, scaledBack.ToDouble(), 1e-12);

    // Exponents past the supported +/-10000 bound fail cleanly instead of silently clamping.
    BigFloat overflowed;
    ASSERT_FALSE(BigFloat::TryParse("1e50000", overflowed));
    ASSERT_FALSE(BigFloat::TryParse("1e-50000", overflowed));

    // Extreme positive exponent formatting (exp > 64) falls back cleanly without UB or empty output.
    const BigFloat giant = BigFloat::FromMantExp(1.5, 5000);
    const std::string giantStr = giant.ToString(4);
    ASSERT_FALSE(giantStr.empty());
}

TEST_CASE(HighPrecision, BigFloat_SqrAndMulUnderflowFlushToZeroWithoutExponentWrap)
{
    // Repeated squaring of a small nonzero value (as occurs near superattracting Julia cycles)
    // must flush to exact zero rather than wrapping signed 32-bit `exp` to a huge positive exponent.
    BigFloat v(1e-14);
    const BigFloat limit(65536.0);
    for (int i = 0; i < 64; ++i)
    {
        v = v.Sqr();
        ASSERT_LT(BigFloat::CompareMagnitude(v, limit), 0);
        if (i < 4)
        {
            ASSERT_FALSE(v.IsZero());
        }
    }
    ASSERT_TRUE(v.IsZero());

    // Multiplication of two tiny values must also flush cleanly to zero.
    BigFloat tiny = BigFloat::FromMantExp(1.0, -640000000);
    ASSERT_FALSE(tiny.IsZero());
    for (int i = 0; i < 16; ++i)
    {
        tiny = tiny.Mul(tiny);
    }
    ASSERT_TRUE(tiny.IsZero());
}

TEST_CASE(HighPrecision, BigFloat_SpecialDoublesAndFrexpMantExpRoundTrip)
{
    // Non-finite doubles flush safely to zero; subnormals and negative values preserve exact sign and magnitude.
    ASSERT_TRUE(BigFloat(std::numeric_limits<double>::quiet_NaN()).IsZero());
    ASSERT_TRUE(BigFloat(std::numeric_limits<double>::infinity()).IsZero());
    ASSERT_TRUE(BigFloat(-std::numeric_limits<double>::infinity()).IsZero());
    ASSERT_TRUE(BigFloat(-0.0).IsZero());

    const double subnormal = std::ldexp(1.0, -1050);
    const BigFloat bfSub(subnormal);
    ASSERT_FALSE(bfSub.IsZero());
    ASSERT_NEAR(subnormal, bfSub.ToDouble(), std::ldexp(1.0, -1070));

    // ToFrexp / FromMantExp round-trip across negative, positive, and extreme exponents beyond double range.
    const BigFloat extreme = BigFloat::FromMantExp(-0.75, -2500);
    ASSERT_FALSE(extreme.IsZero());
    ASSERT_EQ(0.0, extreme.ToDouble()); // Underflows IEEE double cleanly to 0.0
    double mant = 0.0;
    int64_t exp = 0;
    extreme.ToFrexp(mant, exp);
    ASSERT_NEAR(-0.75, mant, 1e-15);
    ASSERT_EQ(int64_t(-2500), exp);
    const BigFloat restored = BigFloat::FromMantExp(mant, exp);
    ASSERT_TRUE(restored == extreme);

    // Overflowing ToDouble saturates to +/- infinity rather than producing NaN or wrapping.
    const BigFloat hugePos = BigFloat::FromMantExp(0.75, 2000);
    const BigFloat hugeNeg = BigFloat::FromMantExp(-0.75, 2000);
    ASSERT_TRUE(std::isinf(hugePos.ToDouble()) && hugePos.ToDouble() > 0.0);
    ASSERT_TRUE(std::isinf(hugeNeg.ToDouble()) && hugeNeg.ToDouble() < 0.0);

    // Zero ToFrexp returns (0.0, 0).
    double zMant = 1.0;
    int64_t zExp = 99;
    BigFloat(0.0).ToFrexp(zMant, zExp);
    ASSERT_EQ(0.0, zMant);
    ASSERT_EQ(int64_t(0), zExp);
}

