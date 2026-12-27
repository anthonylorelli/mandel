#pragma once
#include "pch.h"
#include <type_traits>

namespace TestHarness
{
    template <typename T>
    inline bool IsNaNValue(const T& v) noexcept
    {
        if constexpr (std::is_floating_point_v<std::decay_t<T>>)
        {
            return std::isnan(v);
        }
        else
        {
            (void)v;
            return false;
        }
    }

    class TestFailureException : public std::exception
    {
    public:
        TestFailureException(std::string message, std::string file, int line)
            : m_message(std::move(message)), m_file(std::move(file)), m_line(line)
        {
        }

        const char* what() const noexcept override { return m_message.c_str(); }
        const std::string& File() const noexcept { return m_file; }
        int Line() const noexcept { return m_line; }

    private:
        std::string m_message;
        std::string m_file;
        int m_line;
    };

    template <typename CaughtT>
    inline bool ShouldRethrowTestFailure(const CaughtT& ex) noexcept
    {
        if constexpr (!std::is_same_v<std::decay_t<CaughtT>, TestFailureException> &&
                      std::is_base_of_v<std::decay_t<CaughtT>, TestFailureException>)
        {
            return dynamic_cast<const TestFailureException*>(&ex) != nullptr;
        }
        else
        {
            (void)ex;
            return false;
        }
    }

    struct TestCaseInfo
    {
        std::string suite;
        std::string name;
        std::function<void()> func;
    };

    class TestRegistry
    {
    public:
        static TestRegistry& Instance()
        {
            static TestRegistry s_instance;
            return s_instance;
        }

        void Register(std::string suite, std::string name, std::function<void()> func)
        {
            m_tests.push_back({ std::move(suite), std::move(name), std::move(func) });
        }

        const std::vector<TestCaseInfo>& Tests() const { return m_tests; }

        int Run(int argc, char* argv[])
        {
            // Enable ANSI color codes only when stdout is an interactive Windows console.
            HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
            DWORD dwMode = 0;
            bool useColor = false;
            if (hOut != nullptr && hOut != INVALID_HANDLE_VALUE && GetConsoleMode(hOut, &dwMode))
            {
                useColor = (SetConsoleMode(hOut, dwMode | ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0);
            }

            const char* cReset  = useColor ? "\033[0m"    : "";
            const char* cCyan   = useColor ? "\033[1;36m" : "";
            const char* cWhite  = useColor ? "\033[1;37m" : "";
            const char* cBlue   = useColor ? "\033[1;34m" : "";
            const char* cGreen  = useColor ? "\033[1;32m" : "";
            const char* cRed    = useColor ? "\033[1;31m" : "";
            const char* cYellow = useColor ? "\033[33m"   : "";

            std::string filter;
            bool hasFilter = false;
            bool listOnly = false;

            for (int i = 1; i < argc; ++i)
            {
                std::string arg = argv[i];
                if (arg == "--filter" || arg == "-f")
                {
                    if (i + 1 >= argc)
                    {
                        std::cerr << "Error: " << arg << " requires a filter substring argument.\n";
                        return 2;
                    }
                    filter = argv[++i];
                    hasFilter = true;
                }
                else if (arg == "--list" || arg == "-l")
                {
                    listOnly = true;
                }
                else if (arg == "--help" || arg == "-h")
                {
                    std::cout << "Fractal Studio Unit Test Runner\n"
                              << "Usage: " << argv[0] << " [options]\n\n"
                              << "Options:\n"
                              << "  --filter, -f <text>   Run tests matching substring\n"
                              << "  --list, -l            List all registered tests\n"
                              << "  --help, -h            Show this help message\n";
                    return 0;
                }
                else
                {
                    std::cerr << "Error: Unknown argument: " << arg << "\n"
                              << "Use --help to see supported options.\n";
                    return 2;
                }
            }

            if (listOnly)
            {
                std::cout << "Registered Tests (" << m_tests.size() << " total):\n";
                for (const auto& test : m_tests)
                {
                    std::cout << "  " << test.suite << "." << test.name << "\n";
                }
                return 0;
            }

            std::vector<const TestCaseInfo*> matchedTests;
            for (const auto& test : m_tests)
            {
                std::string fullName = test.suite + "." + test.name;
                if (!hasFilter || filter.empty() || fullName.find(filter) != std::string::npos)
                {
                    matchedTests.push_back(&test);
                }
            }

            if (matchedTests.empty())
            {
                if (hasFilter)
                {
                    std::cerr << "Error: Filter \"" << filter << "\" matched 0 of " << m_tests.size() << " registered tests.\n";
                }
                else
                {
                    std::cerr << "Error: No unit tests are registered.\n";
                }
                return 1;
            }

            std::cout << cCyan << "======================================================================" << cReset << "\n";
            std::cout << cWhite << "                   FRACTAL STUDIO UNIT TESTS                          " << cReset << "\n";
            std::cout << cCyan << "======================================================================" << cReset << "\n";
            if (hasFilter && !filter.empty())
            {
                std::cout << "Filter: \"" << filter << "\" (matched " << matchedTests.size() << " of " << m_tests.size() << " tests)\n\n";
            }
            else
            {
                std::cout << "Running " << matchedTests.size() << " test cases...\n\n";
            }

            int passedCount = 0;
            int failedCount = 0;
            std::vector<std::string> failedNames;
            const auto suiteStart = std::chrono::high_resolution_clock::now();

            for (const auto* pTest : matchedTests)
            {
                std::string fullName = pTest->suite + "." + pTest->name;
                std::cout << cBlue << "[ RUN      ]" << cReset << " " << fullName << "\n" << std::flush;

                bool testPassed = false;
                std::string failureMsg;
                std::string failureFile;
                int failureLine = 0;

                const auto testStart = std::chrono::high_resolution_clock::now();
                try
                {
                    pTest->func();
                    testPassed = true;
                }
                catch (const TestFailureException& ex)
                {
                    testPassed = false;
                    failureMsg = ex.what();
                    failureFile = ex.File();
                    failureLine = ex.Line();
                }
                catch (const std::exception& ex)
                {
                    testPassed = false;
                    failureMsg = std::string("Unhandled exception: ") + ex.what();
                }
                catch (...)
                {
                    testPassed = false;
                    failureMsg = "Unhandled non-std::exception thrown!";
                }

                const auto testEnd = std::chrono::high_resolution_clock::now();
                const std::chrono::duration<double, std::milli> elapsed = testEnd - testStart;

                if (testPassed)
                {
                    passedCount++;
                    std::cout << cGreen << "[       OK ]" << cReset << " " << fullName
                              << " (" << std::fixed << std::setprecision(2) << elapsed.count() << " ms)\n";
                }
                else
                {
                    failedCount++;
                    failedNames.push_back(fullName);
                    std::cout << cRed << "[  FAILED  ]" << cReset << " " << fullName
                              << " (" << std::fixed << std::setprecision(2) << elapsed.count() << " ms)\n";
                    if (!failureFile.empty())
                    {
                        std::cout << "             " << cYellow << failureFile << ":" << failureLine << cReset << "\n";
                    }
                    std::cout << "             " << cRed << failureMsg << cReset << "\n";
                }
            }

            const auto suiteEnd = std::chrono::high_resolution_clock::now();
            const std::chrono::duration<double, std::milli> suiteElapsed = suiteEnd - suiteStart;

            std::cout << cCyan << "======================================================================" << cReset << "\n";
            if (failedCount == 0)
            {
                std::cout << cGreen << "[  PASSED  ]" << cReset << " All " << passedCount << " tests passed! ("
                          << std::fixed << std::setprecision(1) << suiteElapsed.count() << " ms total)\n";
            }
            else
            {
                std::cout << cRed << "[  FAILED  ]" << cReset << " " << failedCount << " of " << matchedTests.size()
                          << " tests failed! (" << std::fixed << std::setprecision(1) << suiteElapsed.count() << " ms total)\n";
                for (const auto& name : failedNames)
                {
                    std::cout << "             " << cRed << "- " << name << cReset << "\n";
                }
            }
            std::cout << cCyan << "======================================================================" << cReset << "\n" << std::flush;

            return (failedCount == 0) ? 0 : 1;
        }

    private:
        TestRegistry() = default;
        std::vector<TestCaseInfo> m_tests;
    };

    struct TestRegistrar
    {
        TestRegistrar(const char* suite, const char* name, std::function<void()> func)
        {
            TestRegistry::Instance().Register(suite, name, std::move(func));
        }
    };
}

#define TEST_CASE(suite, name) \
    static void Test_##suite##_##name(); \
    static const ::TestHarness::TestRegistrar s_registrar_##suite##_##name(#suite, #name, Test_##suite##_##name); \
    static void Test_##suite##_##name()

#define ASSERT_TRUE(condition) \
    do { \
        if (!(condition)) { \
            std::ostringstream _th_ss; \
            _th_ss << "Assertion failed: ASSERT_TRUE(" #condition ")"; \
            throw ::TestHarness::TestFailureException(_th_ss.str(), __FILE__, __LINE__); \
        } \
    } while (0)

#define ASSERT_FALSE(condition) \
    do { \
        if (condition) { \
            std::ostringstream _th_ss; \
            _th_ss << "Assertion failed: ASSERT_FALSE(" #condition ") was true"; \
            throw ::TestHarness::TestFailureException(_th_ss.str(), __FILE__, __LINE__); \
        } \
    } while (0)

#define ASSERT_EQ(expected, actual) \
    do { \
        auto _th_exp = (expected); \
        auto _th_act = (actual); \
        if (!(_th_exp == _th_act)) { \
            std::ostringstream _th_ss; \
            _th_ss << "Assertion failed: ASSERT_EQ(" #expected ", " #actual ")\n" \
                   << "             Expected: " << _th_exp << "\n" \
                   << "             Actual:   " << _th_act; \
            throw ::TestHarness::TestFailureException(_th_ss.str(), __FILE__, __LINE__); \
        } \
    } while (0)

#define ASSERT_NE(val1, val2) \
    do { \
        auto _th_v1 = (val1); \
        auto _th_v2 = (val2); \
        if (::TestHarness::IsNaNValue(_th_v1) || ::TestHarness::IsNaNValue(_th_v2) || _th_v1 == _th_v2) { \
            std::ostringstream _th_ss; \
            _th_ss << "Assertion failed: ASSERT_NE(" #val1 ", " #val2 ") values were " << _th_v1 << " and " << _th_v2; \
            throw ::TestHarness::TestFailureException(_th_ss.str(), __FILE__, __LINE__); \
        } \
    } while (0)

#define ASSERT_NEAR(expected, actual, tolerance) \
    do { \
        double _th_exp = static_cast<double>(expected); \
        double _th_act = static_cast<double>(actual); \
        double _th_tol = static_cast<double>(tolerance); \
        double _th_diff = std::abs(_th_exp - _th_act); \
        if (!(_th_diff <= _th_tol)) { \
            std::ostringstream _th_ss; \
            _th_ss << "Assertion failed: ASSERT_NEAR(" #expected ", " #actual ", " #tolerance ")\n" \
                   << "             Expected:  " << std::setprecision(15) << _th_exp << "\n" \
                   << "             Actual:    " << std::setprecision(15) << _th_act << "\n" \
                   << "             Diff:      " << std::setprecision(15) << _th_diff << " (tolerance: " << _th_tol << ")"; \
            throw ::TestHarness::TestFailureException(_th_ss.str(), __FILE__, __LINE__); \
        } \
    } while (0)

#define ASSERT_GT(val1, val2) \
    do { \
        auto _th_v1 = (val1); \
        auto _th_v2 = (val2); \
        if (!(_th_v1 > _th_v2)) { \
            std::ostringstream _th_ss; \
            _th_ss << "Assertion failed: ASSERT_GT(" #val1 ", " #val2 ")\n" \
                   << "             Value 1: " << _th_v1 << "\n" \
                   << "             Value 2: " << _th_v2; \
            throw ::TestHarness::TestFailureException(_th_ss.str(), __FILE__, __LINE__); \
        } \
    } while (0)

#define ASSERT_LT(val1, val2) \
    do { \
        auto _th_v1 = (val1); \
        auto _th_v2 = (val2); \
        if (!(_th_v1 < _th_v2)) { \
            std::ostringstream _th_ss; \
            _th_ss << "Assertion failed: ASSERT_LT(" #val1 ", " #val2 ")\n" \
                   << "             Value 1: " << _th_v1 << "\n" \
                   << "             Value 2: " << _th_v2; \
            throw ::TestHarness::TestFailureException(_th_ss.str(), __FILE__, __LINE__); \
        } \
    } while (0)

#define ASSERT_GE(val1, val2) \
    do { \
        auto _th_v1 = (val1); \
        auto _th_v2 = (val2); \
        if (!(_th_v1 >= _th_v2)) { \
            std::ostringstream _th_ss; \
            _th_ss << "Assertion failed: ASSERT_GE(" #val1 ", " #val2 ")\n" \
                   << "             Value 1: " << _th_v1 << "\n" \
                   << "             Value 2: " << _th_v2; \
            throw ::TestHarness::TestFailureException(_th_ss.str(), __FILE__, __LINE__); \
        } \
    } while (0)

#define ASSERT_LE(val1, val2) \
    do { \
        auto _th_v1 = (val1); \
        auto _th_v2 = (val2); \
        if (!(_th_v1 <= _th_v2)) { \
            std::ostringstream _th_ss; \
            _th_ss << "Assertion failed: ASSERT_LE(" #val1 ", " #val2 ")\n" \
                   << "             Value 1: " << _th_v1 << "\n" \
                   << "             Value 2: " << _th_v2; \
            throw ::TestHarness::TestFailureException(_th_ss.str(), __FILE__, __LINE__); \
        } \
    } while (0)

#define ASSERT_THROWS(expr, exType) \
    do { \
        bool _th_caught = false; \
        try { \
            (void)(expr); \
        } catch (const exType& _th_caught_ex) { \
            if (::TestHarness::ShouldRethrowTestFailure(_th_caught_ex)) { \
                throw; \
            } \
            _th_caught = true; \
        } catch (...) { \
            try { \
                throw; \
            } catch (const ::TestHarness::TestFailureException&) { \
                throw; \
            } catch (const std::exception& _th_ex) { \
                std::ostringstream _th_ss; \
                _th_ss << "Assertion failed: ASSERT_THROWS(" #expr ", " #exType ")\n" \
                       << "             Threw unexpected std::exception: " << _th_ex.what(); \
                throw ::TestHarness::TestFailureException(_th_ss.str(), __FILE__, __LINE__); \
            } catch (...) { \
                std::ostringstream _th_ss; \
                _th_ss << "Assertion failed: ASSERT_THROWS(" #expr ", " #exType ") threw unexpected non-std::exception"; \
                throw ::TestHarness::TestFailureException(_th_ss.str(), __FILE__, __LINE__); \
            } \
        } \
        if (!_th_caught) { \
            std::ostringstream _th_ss; \
            _th_ss << "Assertion failed: ASSERT_THROWS(" #expr ", " #exType ") did not throw"; \
            throw ::TestHarness::TestFailureException(_th_ss.str(), __FILE__, __LINE__); \
        } \
    } while (0)
