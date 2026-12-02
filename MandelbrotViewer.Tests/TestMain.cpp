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
}

int main(int argc, char* argv[])
{
    return TestHarness::TestRegistry::Instance().Run(argc, argv);
}
