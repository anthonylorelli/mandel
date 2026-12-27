#include "pch.h"
#include "TestHarness.h"

TEST_CASE(TestHarness, MacroHygieneAndAssertThrows)
{
    // Local variables matching historical macro internals must not shadow or break assertions.
    const double diff = 0.0;
    const int exp_val = 7;
    const int act_val = 7;
    const int v1 = 3;
    const int v2 = 9;
    const int ss = 42;

    ASSERT_TRUE(ss == 42);
    ASSERT_FALSE(ss == 0);
    ASSERT_EQ(exp_val, act_val);
    ASSERT_NE(v1, v2);
    ASSERT_LT(v1, v2);
    ASSERT_GT(v2, v1);
    ASSERT_LE(v1, ss);
    ASSERT_GE(ss, v2);
    ASSERT_NEAR(diff, 0.0, 1e-12);

    std::vector<int> empty;
    ASSERT_THROWS(empty.at(0), std::out_of_range);
    ASSERT_THROWS(empty.at(0), std::exception);

    // ASSERT_THROWS must fail when expression does not throw, throws wrong std::exception, or throws non-std::exception.
    ASSERT_THROWS([&]() { ASSERT_THROWS(void(0), std::runtime_error); }(), ::TestHarness::TestFailureException);
    ASSERT_THROWS([&]() { ASSERT_THROWS([&]() { throw std::invalid_argument("wrong"); }(), std::out_of_range); }(), ::TestHarness::TestFailureException);
    ASSERT_THROWS([&]() { ASSERT_THROWS([&]() { throw 123; }(), std::runtime_error); }(), ::TestHarness::TestFailureException);

    // ASSERT_THROWS(..., std::exception) must NOT swallow an inner TestFailureException!
    ASSERT_THROWS(
        [&]() { ASSERT_THROWS([&]() { ASSERT_EQ(1, 2); }(), std::exception); }(),
        ::TestHarness::TestFailureException);

    // Non-polymorphic exception type support.
    ASSERT_THROWS([&]() { throw 7; }(), int);

    // All numeric assertions (including ASSERT_NE and ASSERT_NEAR) must reject NaN.
    const double nanVal = std::numeric_limits<double>::quiet_NaN();
    ASSERT_THROWS([&]() { ASSERT_EQ(nanVal, nanVal); }(), ::TestHarness::TestFailureException);
    ASSERT_THROWS([&]() { ASSERT_NE(nanVal, nanVal); }(), ::TestHarness::TestFailureException);
    ASSERT_THROWS([&]() { ASSERT_NE(nanVal, 1.0); }(), ::TestHarness::TestFailureException);
    ASSERT_THROWS([&]() { ASSERT_NEAR(nanVal, 0.0, 1.0); }(), ::TestHarness::TestFailureException);
    ASSERT_THROWS([&]() { ASSERT_NEAR(0.0, nanVal, 1.0); }(), ::TestHarness::TestFailureException);
    ASSERT_THROWS([&]() { ASSERT_LT(nanVal, 1.0); }(), ::TestHarness::TestFailureException);
    ASSERT_THROWS([&]() { ASSERT_GT(nanVal, 1.0); }(), ::TestHarness::TestFailureException);
    ASSERT_THROWS([&]() { ASSERT_LE(nanVal, 1.0); }(), ::TestHarness::TestFailureException);
    ASSERT_THROWS([&]() { ASSERT_GE(nanVal, 1.0); }(), ::TestHarness::TestFailureException);
}

int main(int argc, char* argv[])
{
    return TestHarness::TestRegistry::Instance().Run(argc, argv);
}
