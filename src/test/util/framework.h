// Copyright (c) 2026-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
#ifndef BITCOIN_TEST_UTIL_FRAMEWORK_H
#define BITCOIN_TEST_UTIL_FRAMEWORK_H

#include <test/util/common.h>
#include <tinyformat.h>
#include <util/macros.h>

#include <concepts>
#include <cstddef>
#include <cstring>
#include <functional>
#include <limits>
#include <optional>
#include <ostream>
#include <ranges>
#include <source_location>
#include <sstream>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace framework {

/** Place-holder fixture that is overridden by test suites. */
struct EmptyFixture {
};

/**
 * At namespace scope we can only compile declarations and no bare expressions.
 * This allows macros to place function pointers in the registry.
 */
struct Registrar {
    Registrar(const char* suite, const char* name, void (*fn)());
};

/** Path to the test binary */
const char* executable_path();

enum class LogLevel {
    Nothing = 0,
    Error = 1,
    Info = 2,
    TestSuite = 3,
    All = 4,
    Unknown = 99,
};

LogLevel current_log_level();

void write_log(const std::string& msg);

template <typename... Args>
void log(LogLevel level, tfm::FormatStringCheck<sizeof...(Args)> fmt, const Args&... args)
{
    if (current_log_level() >= level) write_log(tfm::format(fmt, args...));
}

/** The type has a `<<` operator or a `ToString` method. */
template <typename T>
concept streamable = requires(std::ostream& os, const T& value) { os << value; };

/** C style strings are compared by contents not pointer value, so these are handled separately. */
template <typename T>
concept is_cstring = std::is_same_v<std::decay_t<T>, const char*> || std::is_same_v<std::decay_t<T>, char*>;

/** Bytes are printed as hex. */
template <typename T>
concept byte_like = std::same_as<T, std::byte> || std::same_as<T, unsigned char> ||
                    std::same_as<T, signed char> || std::same_as<T, char8_t>;

/** Used to identify integers which are compared using `std::cmp_*` */
template <typename T>
concept is_non_bool_char_int = std::integral<T> &&
                               !std::same_as<T, bool> &&
                               !std::same_as<T, char> &&
                               !std::same_as<T, wchar_t> &&
                               !std::same_as<T, char8_t>;

/** Compares C strings by contents and mixed-sign integers with `int_cmp`, e.g. `-1 == UINT_MAX` is false. */
template <typename T, typename U, typename Op, typename IntCmp>
bool compare(const T& lhs, const U& rhs, Op op, IntCmp int_cmp)
{
    if constexpr (is_cstring<T> && is_cstring<U>) {
        const char *l{lhs}, *r{rhs};
        return (l && r) ? op(std::strcmp(l, r), 0) : op(l, r);
    } else if constexpr (is_non_bool_char_int<T> && is_non_bool_char_int<U>) {
        return int_cmp(lhs, rhs);
    } else {
        return static_cast<bool>(op(lhs, rhs));
    }
}

/** Stringify overloads for common types. */
std::string stringify(bool v);
std::string stringify(std::nullptr_t);
std::string stringify(std::nullopt_t);

std::string stringify(const char* s);
inline std::string stringify(char* s) { return stringify(static_cast<const char*>(s)); }

/** The main debugging output for most types on test failure. */
template <typename T>
std::string stringify(const T& value)
{
    if constexpr (byte_like<T>) {
        return tfm::format("0x%02x", static_cast<unsigned>(value) & 0xffU);
    } else if constexpr (std::is_pointer_v<T>) {
        if (!value) return "nullptr";
        std::ostringstream os;
        os << static_cast<const void*>(value);
        return os.str();
    } else if constexpr (streamable<T>) {
        std::ostringstream os;
        if constexpr (std::is_floating_point_v<T>) {
            os.precision(std::numeric_limits<T>::max_digits10);
        } else {
            os.precision(std::numeric_limits<double>::max_digits10);
        }
        os << value;
        return os.str();
    } else if constexpr (std::ranges::range<T>) { // A range of `T` can be printed as a list of `T` when debugging
        std::string out{"["};
        for (bool first{true}; const auto& e : value) {
            if (!first) out += ", ";
            first = false;
            out += stringify(e);
        }
        return out + "]";
    } else {
        static_assert(streamable<T>, "Please provide an operator<<(std::ostream&, const T&) for formatting. Otherwise, a test failure will not be able to display the differing objects. Alternatively, use CHECK_NO_DISPLAY to disable display of the objects completely.");
    }
}

/** Result after evaluating a test expression. */
struct Result {
    std::optional<std::string> failed_expression;

    static Result ok()
    {
        return {std::nullopt};
    }

    static Result failed(std::string&& expression)
    {
        return {std::move(expression)};
    }

    bool is_ok() const noexcept
    {
        return !failed_expression.has_value();
    }
};

class TestContext;

/**
 * Pushes contextual info on construction, pops it on destruction. The info is
 * appended to any check failure recorded while this guard is in scope.
 * */
class InfoScopeGuard
{
    TestContext& m_ctx;

public:
    explicit InfoScopeGuard(std::string info);
    ~InfoScopeGuard() noexcept;
    InfoScopeGuard(const InfoScopeGuard&) = delete;
    InfoScopeGuard& operator=(const InfoScopeGuard&) = delete;
    InfoScopeGuard(InfoScopeGuard&&) = delete;
    InfoScopeGuard& operator=(InfoScopeGuard&&) = delete;
};

/** Name of the test currently running, in `suite::case` form. */
std::string current_test_full_name();

template <std::ranges::range R1, std::ranges::range R2>
    requires std::equality_comparable_with<std::ranges::range_value_t<R1>, std::ranges::range_value_t<R2>>
Result check_equal_ranges(const R1& r1, const R2& r2)
{
    std::size_t idx{0};
    auto it1{std::ranges::begin(r1)};
    auto it2{std::ranges::begin(r2)};
    const auto end1{std::ranges::end(r1)};
    const auto end2{std::ranges::end(r2)};

    while (it1 != end1 && it2 != end2) {
        const std::ranges::range_value_t<R1>& e1{*it1};
        const std::ranges::range_value_t<R2>& e2{*it2};
        if (!compare(e1, e2, std::equal_to{}, [](auto a, auto b) { return std::cmp_equal(a, b); })) {
            return Result::failed("[index " + stringify(idx) + "]: " + stringify(e1) + " != " + stringify(e2));
        }
        ++it1;
        ++it2;
        ++idx;
    }
    if (it1 != end1 || it2 != end2) {
        const auto sz1 = idx + static_cast<std::size_t>(std::ranges::distance(it1, end1));
        const auto sz2 = idx + static_cast<std::size_t>(std::ranges::distance(it2, end2));
        return Result::failed("size mismatch: " + stringify(sz1) + " != " + stringify(sz2));
    }
    return Result::ok();
}

/** A captured expression is used to stringify the result before evaluation.
 * When an expression evaluates to `false`, the string is reported to the user. */
template <typename T>
struct CapturedExpression {
    const T& lhs;

    /** No right-hand-side exists to evaluate. */
    operator Result() const
    {
        return static_cast<bool>(lhs) ? Result::ok() : Result::failed(stringify(lhs));
    }

    /** The captured expression cannot preserve operator semantics, so this operator must be removed.
     * If you have made it to this line of source because your test is not compiling, try wrapping
     * the conditions in `( ... )`. */
    template <typename U>
    auto operator|(const U&) = delete;

    /** The captured expression cannot preserve operator semantics, so this operator must be removed.
     * If you have made it to this line of source because your test is not compiling, try wrapping
     * the conditions in `( ... )`. */
    template <typename U>
    auto operator||(const U&) = delete;

    /** The captured expression cannot preserve operator semantics, so this operator must be removed.
     * If you have made it to this line of source because your test is not compiling, try wrapping
     * the conditions in `( ... )`. */
    template <typename U>
    auto operator&(const U&) = delete;

    /** The captured expression cannot preserve operator semantics, so this operator must be removed.
     * If you have made it to this line of source because your test is not compiling, try wrapping
     * the conditions in `( ... )`. */
    template <typename U>
    auto operator&&(const U&) = delete;

#define DECOMPOSE_OP(op, fn, cmp)                                                                         \
    template <typename U>                                                                                 \
    Result operator op(const U& rhs) const                                                                \
    {                                                                                                     \
        if (compare(lhs, rhs, fn{}, [](auto l, auto r) { return cmp(l, r); })) return Result::ok();       \
        return Result::failed(stringify(lhs) + " " #op " " + stringify(rhs));                             \
    }

    DECOMPOSE_OP(==, std::equal_to, std::cmp_equal)
    DECOMPOSE_OP(!=, std::not_equal_to, std::cmp_not_equal)
    DECOMPOSE_OP(<, std::less, std::cmp_less)
    DECOMPOSE_OP(<=, std::less_equal, std::cmp_less_equal)
    DECOMPOSE_OP(>, std::greater, std::cmp_greater)
    DECOMPOSE_OP(>=, std::greater_equal, std::cmp_greater_equal)
#undef DECOMPOSE_OP
};

/** Decomposer overloads a high-precedence operator so the expression is captured before evaluation. */
struct Decomposer {
    template <typename T>
    CapturedExpression<T> operator<=(const T& lhs) const
    {
        return {lhs};
    }
};


void record_check(const Result& result, const char* kind, const char* expr, const std::string& message = {},
                  std::source_location loc = std::source_location::current());

/** Like `record_check`, but aborts the current test on failure. Fails without aborting on a child thread. */
void record_require(const Result& result, const char* kind, const char* expr, const std::string& message = {},
                    std::source_location loc = std::source_location::current());

/** Returns `what()` of the exception currently being handled, or "unknown exception". */
std::string exception_what();

std::vector<const char*> user_args();

} // namespace framework

using btc_suite_fixture = ::framework::EmptyFixture;
inline constexpr const char* btc_suite_name = "";

/** The `Decomposer` uses operator precedence to capture expressions, which
 * gives a warning that the `<=` will be evaluated before `==`. This is by design.
 */
#if defined(__GNUC__) || defined(__clang__)
#define BITCOIN_TEST_DIAG_PUSH     \
    _Pragma("GCC diagnostic push") \
        _Pragma("GCC diagnostic ignored \"-Wparentheses\"")

#define BITCOIN_TEST_DIAG_POP \
    _Pragma("GCC diagnostic pop")
#else
#define BITCOIN_TEST_DIAG_PUSH
#define BITCOIN_TEST_DIAG_POP
#endif

/** Register a test case using the enclosing suite's fixture, or no fixture if none is set.
 *
 *  e.g: `TEST_CASE(my_test) { ... }`
 * */
#define TEST_CASE(name) FIXTURE_TEST_CASE(name, btc_suite_fixture)

// In reference to the macro below:
// The first anon namespace is so two translation units may each declare a
// `btc_test_fixture_my_test` if they both define a test named `my_test`.
// The following namespace is named after the test to give a per-test isolation,
// so one translation unit may have multiple fixture tests, each defining `Impl`,
// and a duplicate test name in a suite is a redefinition error. The `Impl`
// inheritance from `Fixture` allows access to the members of `Fixture` from
// the test case. The function pointer is then forward declared, and
// is implement with the `runner()` function. That runner is registered
// with the test suite so it may be called later. Finally the function
// body is defined by the user.

/** Register a test case using a specified fixture.
 *
 * e.g: `FIXTURE_TEST_CASE(my_chain_test, SomeChainInit) { ... }`
 * */
#define FIXTURE_TEST_CASE(name, Fixture)                               \
    namespace {                                                        \
    namespace btc_test_fixture_##name {                                \
    struct Impl : Fixture {                                            \
        void btc_test_run();                                           \
    };                                                                 \
    static void runner()                                               \
    {                                                                  \
        Impl impl;                                                     \
        impl.btc_test_run();                                           \
    }                                                                  \
    static ::framework::Registrar reg{btc_suite_name, #name, &runner}; \
    }                                                                  \
    }                                                                  \
    void btc_test_fixture_##name::Impl::btc_test_run()

/** Set the current test suite and override the `EmptyFixture`. Add a suite level namespace as well. */
#define TEST_SUITE_BEGIN(suite, ...)                   \
    namespace suite {                                  \
    __VA_OPT__(using btc_suite_fixture = __VA_ARGS__;) \
    inline constexpr const char* btc_suite_name = #suite;

/** Close the test suite. */
#define TEST_SUITE_END() }

// The `do... while` syntax is to allow users to write `CHECK(expr);`
// in a `if` block, for instance. Otherwise, there would be a trailing
// `;` after expansion. The compiler can optimize this behavior away.

/**
 * Evaluate an expression and record if it is true or false.
 * An optional failure message is supported as a second argument.
 *
 * Example: CHECK(a == b, "context: a=" << a << " b=" << b);
 *
 * Comparison operators are evaluated as defined, with the exception of two cases:
 * 1. C strings are compared by value, not pointer, same behavior as `Boost.Test`
 * 2. Integers are compared with `std::cmp*` to avoid unintended overflows or underflows.
 */
#define CHECK(expr, ...)                                                         \
    do {                                                                         \
        BITCOIN_TEST_DIAG_PUSH                                                   \
        ::framework::Result btc_test_res_ = ::framework::Decomposer{} <= expr;   \
        BITCOIN_TEST_DIAG_POP                                                    \
        std::string btc_test_msg_;                                               \
        __VA_OPT__(if (!btc_test_res_.is_ok()) {                                 \
            std::ostringstream btc_test_os_;                                     \
            btc_test_os_ << __VA_ARGS__;                                         \
            btc_test_msg_ = btc_test_os_.str();                                  \
        })                                                                       \
        ::framework::record_check(btc_test_res_, "CHECK", #expr, btc_test_msg_); \
    } while (false)

/** Same as CHECK, however in the case of failure, no meaningful
 * expression will be output. This macro should generally be avoided,
 * unless the type does not having a meaningful output. */
#define CHECK_NO_DISPLAY(expr, ...)                                                             \
    do {                                                                                        \
        auto btc_test_res_ = static_cast<bool>(expr) ?                                          \
                                 ::framework::Result::ok() :                                    \
                                 ::framework::Result::failed(                                   \
                                     "Unable to produce an expression. "                        \
                                     "If you are unable to use CHECK, try implementing `<<`."); \
        std::string btc_test_msg_;                                                              \
        __VA_OPT__(if (!btc_test_res_.is_ok()) {                                                \
            std::ostringstream btc_test_os_;                                                    \
            btc_test_os_ << __VA_ARGS__;                                                        \
            btc_test_msg_ = btc_test_os_.str();                                                 \
        })                                                                                      \
        ::framework::record_check(btc_test_res_, "CHECK", #expr, btc_test_msg_);                \
    } while (false)

/** Like CHECK, but aborts the current test on failure by throwing.
 * Subsequent checks in the test are skipped. Use CHECK from child threads,
 * because throwing in a child thread cannot abort the parent test.
 *
 * Accepts the same optional stream-style failure message as CHECK. */
#define REQUIRE(expr, ...)                                                           \
    do {                                                                             \
        BITCOIN_TEST_DIAG_PUSH                                                       \
        ::framework::Result btc_test_res_ = ::framework::Decomposer{} <= expr;       \
        BITCOIN_TEST_DIAG_POP                                                        \
        std::string btc_test_msg_;                                                   \
        __VA_OPT__(if (!btc_test_res_.is_ok()) {                                     \
            std::ostringstream btc_test_os_;                                         \
            btc_test_os_ << __VA_ARGS__;                                             \
            btc_test_msg_ = btc_test_os_.str();                                      \
        })                                                                           \
        ::framework::record_require(btc_test_res_, "REQUIRE", #expr, btc_test_msg_); \
    } while (false)

/** Same as REQUIRE, however in the case of failure, no meaningful
 * expression will be output. This macro should generally be avoided,
 * unless the type does not having a meaningful output. */
#define REQUIRE_NO_DISPLAY(expr, ...)                                                             \
    do {                                                                                          \
        auto btc_test_res_ = static_cast<bool>(expr) ?                                            \
                                 ::framework::Result::ok() :                                      \
                                 ::framework::Result::failed(                                     \
                                     "Unable to produce an expression. "                          \
                                     "If you are unable to use REQUIRE, try implementing `<<`."); \
        std::string btc_test_msg_;                                                                \
        __VA_OPT__(if (!btc_test_res_.is_ok()) {                                                  \
            std::ostringstream btc_test_os_;                                                      \
            btc_test_os_ << __VA_ARGS__;                                                          \
            btc_test_msg_ = btc_test_os_.str();                                                   \
        })                                                                                        \
        ::framework::record_require(btc_test_res_, "REQUIRE", #expr, btc_test_msg_);              \
    } while (false)

/** Compares two ranges element-wise, reporting the first differing index or a size mismatch.
 *
 * Example: CHECK_EQUAL_RANGES(actual_bytes, expected_bytes); */
#define CHECK_EQUAL_RANGES(r1, r2)                                                                                  \
    do {                                                                                                            \
        ::framework::record_check(::framework::check_equal_ranges((r1), (r2)), "CHECK_EQUAL_RANGES", #r1 ", " #r2); \
    } while (false)

/** Passes if `expr` throws any exception. */
#define CHECK_THROWS(expr)                                               \
    do {                                                                 \
        ::framework::Result btc_test_res_{::framework::Result::failed(   \
            "expression did not throw")};                                \
        try {                                                            \
            expr;                                                        \
        } catch (...) {                                                  \
            btc_test_res_ = ::framework::Result::ok();                   \
        }                                                                \
        ::framework::record_check(btc_test_res_, "CHECK_THROWS", #expr); \
    } while (false)

/** Passes if `expr` does NOT throw any exception. */
#define CHECK_NOTHROW(expr)                                               \
    do {                                                                  \
        ::framework::Result btc_test_res_{::framework::Result::ok()};     \
        try {                                                             \
            expr;                                                         \
        } catch (...) {                                                   \
            btc_test_res_ = ::framework::Result::failed(                  \
                "unexpectedly threw: " + ::framework::exception_what());  \
        }                                                                 \
        ::framework::record_check(btc_test_res_, "CHECK_NOTHROW", #expr); \
    } while (false)

/** Like CHECK_NOTHROW, but aborts the current test on failure. Use
 * CHECK_NOTHROW from child threads. */
#define REQUIRE_NOTHROW(expr)                                                 \
    do {                                                                      \
        ::framework::Result btc_test_res_{::framework::Result::ok()};         \
        try {                                                                 \
            expr;                                                             \
        } catch (...) {                                                       \
            btc_test_res_ = ::framework::Result::failed(                      \
                "unexpectedly threw: " + ::framework::exception_what());      \
        }                                                                     \
        ::framework::record_require(btc_test_res_, "REQUIRE_NOTHROW", #expr); \
    } while (false)

/** Passes only if `expr` throws an exception derived from `ExceptionType`. */
#define CHECK_THROWS_AS(expr, ExceptionType)                                          \
    do {                                                                              \
        ::framework::Result btc_test_res_{::framework::Result::failed(                \
            "expression did not throw")};                                             \
        try {                                                                         \
            expr;                                                                     \
        } catch (ExceptionType const&) {                                              \
            btc_test_res_ = ::framework::Result::ok();                                \
        } catch (...) {                                                               \
            btc_test_res_ = ::framework::Result::failed(                              \
                "threw unexpected exception type: " + ::framework::exception_what()); \
        }                                                                             \
        ::framework::record_check(btc_test_res_, "CHECK_THROWS_AS", #expr);           \
    } while (false)

/** Passes only if `expr` throws an exception derived from `ExceptionType`
 * and `Predicate(caught)` returns true. Useful for inspecting e.what() or
 * other fields of the caught exception.
 *
 * Example:
 *   CHECK_EXCEPTION(parse(input), ParseError,
 *                   [](const ParseError& e) { return e.line == 3; }); */
#define CHECK_EXCEPTION(expr, ExceptionType, Predicate)                                                                    \
    do {                                                                                                                   \
        ::framework::Result btc_test_res_{::framework::Result::failed(                                                     \
            "expression did not throw expected type")};                                                                    \
        try {                                                                                                              \
            expr;                                                                                                          \
        } catch (ExceptionType const& btc_test_e_) {                                                                       \
            btc_test_res_ = Predicate(btc_test_e_) ? ::framework::Result::ok() :                                           \
                                                     ::framework::Result::failed("threw expected type, predicate failed"); \
        } catch (...) {                                                                                                    \
            btc_test_res_ = ::framework::Result::failed(                                                                   \
                "threw unexpected exception type: " + ::framework::exception_what());                                      \
        }                                                                                                                  \
        ::framework::record_check(btc_test_res_, "CHECK_EXCEPTION", #expr);                                                \
    } while (false)

/** Unconditionally records a failure with `msg`. Does not abort the test. */
#define RECORD_ERROR(msg)                                                                               \
    do {                                                                                                \
        std::ostringstream btc_test_os_;                                                                \
        btc_test_os_ << msg;                                                                            \
        ::framework::record_check(::framework::Result::failed(btc_test_os_.str()), "RECORD_ERROR", ""); \
    } while (false)

/** Emits a diagnostic message when the log level is Info or higher.
 * Accepts stream-style expressions: TEST_MESSAGE("x=" << x); */
#define TEST_MESSAGE(msg)                                             \
    do {                                                              \
        std::ostringstream btc_test_os_;                              \
        btc_test_os_ << msg;                                          \
        ::framework::log(::framework::LogLevel::Info, "[INFO]: %s\n", \
                         btc_test_os_.str());                         \
    } while (false)

/** Emits a warning message when `expr` is false. Does not fail the test */
#define WARN_MESSAGE(expr, msg)                                            \
    do {                                                                   \
        if (!(expr)) {                                                     \
            std::ostringstream btc_test_os_;                               \
            btc_test_os_ << msg;                                           \
            ::framework::log(::framework::LogLevel::Error, "[WARN]: %s\n", \
                             btc_test_os_.str());                          \
        }                                                                  \
    } while (false)

/** Pushes contextual info that is appended to any CHECK/REQUIRE failure until
 * the enclosing scope exits. Accepts stream-style expressions.
 *
 * Example: TEST_INFO_SCOPE("i=" << i << " name=" << name); */
#define TEST_INFO_SCOPE(expr)                                              \
    std::ostringstream PASTE2(btc_test_info_os_, __LINE__);                \
    PASTE2(btc_test_info_os_, __LINE__) << expr;                           \
    ::framework::InfoScopeGuard PASTE2(btc_test_info_, __LINE__)           \
    {                                                                      \
        PASTE2(btc_test_info_os_, __LINE__).str()                          \
    }

#define BOOST_CHECK(expr) CHECK_NO_DISPLAY(expr)
#define BOOST_REQUIRE(expr) REQUIRE_NO_DISPLAY(expr)
#define BOOST_TEST(expr) CHECK(expr)
#define BOOST_TEST_REQUIRE(expr) REQUIRE(expr)
#define BOOST_CHECK_MESSAGE(expr, msg) CHECK_NO_DISPLAY(expr, msg)
#define BOOST_REQUIRE_MESSAGE(expr, msg) REQUIRE_NO_DISPLAY(expr, msg)
#define BOOST_CHECK_EQUAL(a, b) CHECK((a) == (b))
#define BOOST_CHECK_NE(a, b) CHECK((a) != (b))
#define BOOST_CHECK_LT(a, b) CHECK((a) < (b))
#define BOOST_CHECK_LE(a, b) CHECK((a) <= (b))
#define BOOST_CHECK_GT(a, b) CHECK((a) > (b))
#define BOOST_CHECK_GE(a, b) CHECK((a) >= (b))
#define BOOST_REQUIRE_EQUAL(a, b) REQUIRE((a) == (b))
#define BOOST_REQUIRE_NE(a, b) REQUIRE((a) != (b))
#define BOOST_REQUIRE_LT(a, b) REQUIRE((a) < (b))
#define BOOST_REQUIRE_LE(a, b) REQUIRE((a) <= (b))
#define BOOST_REQUIRE_GT(a, b) REQUIRE((a) > (b))
#define BOOST_REQUIRE_GE(a, b) REQUIRE((a) >= (b))
#define BOOST_CHECK_THROW(expr, T) CHECK_THROWS_AS(expr, T)
#define BOOST_CHECK_EXCEPTION(expr, T, P) CHECK_EXCEPTION(expr, T, P)
#define BOOST_CHECK_NO_THROW(expr) CHECK_NOTHROW(expr)
#define BOOST_REQUIRE_NO_THROW(expr) REQUIRE_NOTHROW(expr)
#define BOOST_ERROR(msg) RECORD_ERROR(msg)
#define BOOST_TEST_MESSAGE(msg) TEST_MESSAGE(msg)
#define BOOST_WARN_MESSAGE(expr, msg) WARN_MESSAGE(expr, msg)
#define BOOST_CHECK_EQUAL_COLLECTIONS(ab, ae, bb, be) \
    CHECK_EQUAL_RANGES(std::ranges::subrange((ab), (ae)), std::ranges::subrange((bb), (be)))
#define BOOST_AUTO_TEST_CASE(name) FIXTURE_TEST_CASE(name, btc_suite_fixture)
#define BOOST_FIXTURE_TEST_CASE(name, F) \
    using name = F;                      \
    FIXTURE_TEST_CASE(name, F)
#define BOOST_AUTO_TEST_SUITE(name) TEST_SUITE_BEGIN(name)
#define BOOST_FIXTURE_TEST_SUITE(name, F) TEST_SUITE_BEGIN(name, F)
#define BOOST_AUTO_TEST_SUITE_END() TEST_SUITE_END()
#define BOOST_TEST_INFO_SCOPE(expr) TEST_INFO_SCOPE(expr)

#endif // BITCOIN_TEST_UTIL_FRAMEWORK_H
