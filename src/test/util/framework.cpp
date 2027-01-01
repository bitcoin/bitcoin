// Copyright (c) 2026-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <test/util/framework.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <charconv>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <optional>
#include <random>
#include <ranges>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace framework {

namespace {
const char* g_executable_path{""};
LogLevel g_log_level{LogLevel::Error};
std::mutex g_log_mutex;
std::vector<const char*> g_user_args;
std::atomic<TestContext*> g_test_context{nullptr};

TestContext& test_context()
{
    if (auto* context{g_test_context.load(std::memory_order_acquire)}) return *context;
    throw std::logic_error{"test framework assertion used outside an active test case."};
}

struct TestCase {
    const char* suite;
    const char* name;
    void (*fn)();
};

/** Construct-on-first-use list of test cases. Prevents use of a global variable before initialization. */
std::vector<TestCase>& registry()
{
    static std::vector<TestCase> tests;
    return tests;
}

/** Single test metadata. */
struct TestStats {
    int checks{0};
    int failed_checks{0};
};

/** Thrown by REQUIRE on failure to abort the current test. */
struct RequireFailed {
};
} // namespace

Registrar::Registrar(const char* suite, const char* name, void (*fn)())
{
    registry().emplace_back(TestCase{suite, name, fn});
}

/** Path to the test binary */
const char* executable_path() { return g_executable_path; }

LogLevel current_log_level() { return g_log_level; }

std::vector<const char*> user_args() { return g_user_args; }

void write_log(const std::string& msg)
{
    std::scoped_lock lock{g_log_mutex};
    std::cout << msg;
    std::cout.flush();
}

/** Single test context shared across a test and child threads of that test. */
class TestContext
{
private:
    std::atomic<int> m_checks{0};
    std::atomic<int> m_failed{0};
    std::atomic<bool> m_did_throw{false};
    const std::string m_full_name;
    // Some checks are not allowed on child threads.
    const std::thread::id m_owner_thread{std::this_thread::get_id()};
    mutable std::mutex m_scoped_info_mutex;
    // Different threads may have different info messages to print on failure.
    std::unordered_map<std::thread::id, std::vector<std::string>> m_scoped_info_map;

public:
    explicit TestContext(std::string name);
    ~TestContext() noexcept;

    TestContext(const TestContext&) = delete;
    TestContext& operator=(const TestContext&) = delete;
    TestContext(TestContext&&) = delete;
    TestContext& operator=(TestContext&&) = delete;

    const std::string& full_name() const noexcept { return m_full_name; }

    bool on_owner_thread() const noexcept
    {
        return m_owner_thread == std::this_thread::get_id();
    }

    void apply_result(const Result& result) noexcept
    {
        m_checks.fetch_add(1, std::memory_order_relaxed);
        if (!result.is_ok()) {
            m_failed.fetch_add(1, std::memory_order_relaxed);
        }
    }

    void exception_occurred()
    {
        m_did_throw.store(true, std::memory_order_relaxed);
    }

    bool passed() const
    {
        return !m_did_throw.load(std::memory_order_relaxed) && m_failed.load(std::memory_order_relaxed) == 0;
    }

    TestStats stats() const noexcept
    {
        return TestStats{m_checks.load(std::memory_order_relaxed), m_failed.load(std::memory_order_relaxed)};
    }

    void push_scoped_info(std::string info);

    void pop_scoped_info();

    std::optional<std::string> render_scoped_info() const;
};

TestContext::TestContext(std::string name) : m_full_name{std::move(name)}
{
    TestContext* ctx{nullptr};
    if (!g_test_context.compare_exchange_strong(ctx, this, std::memory_order_release, std::memory_order_relaxed)) {
        throw std::logic_error{"only one active test case is allowed per process."};
    }
}

TestContext::~TestContext() noexcept
{
    auto* prev{g_test_context.exchange(nullptr, std::memory_order_release)};
    assert(prev == this);
    (void)prev;
}

void TestContext::push_scoped_info(std::string info)
{
    std::scoped_lock lock{m_scoped_info_mutex};
    m_scoped_info_map[std::this_thread::get_id()].emplace_back(std::move(info));
}

void TestContext::pop_scoped_info()
{
    std::scoped_lock lock{m_scoped_info_mutex};
    auto it = m_scoped_info_map.find(std::this_thread::get_id());
    assert(it != m_scoped_info_map.end() && !it->second.empty());
    it->second.pop_back();
    if (it->second.empty()) m_scoped_info_map.erase(it);
}

std::optional<std::string> TestContext::render_scoped_info() const
{
    std::scoped_lock lock{m_scoped_info_mutex};
    auto it = m_scoped_info_map.find(std::this_thread::get_id());
    if (it == m_scoped_info_map.end() || it->second.empty()) return std::nullopt;
    std::string out;
    const auto& stack = it->second;
    for (std::size_t i = 0; i < stack.size(); ++i) {
        if (i > 0) out += '\n';
        out += "[INFO: ";
        out += stack[i];
        out += ']';
    }
    return out;
}

InfoScopeGuard::InfoScopeGuard(std::string info) : m_ctx{test_context()}
{
    m_ctx.push_scoped_info(std::move(info));
}

InfoScopeGuard::~InfoScopeGuard() noexcept { m_ctx.pop_scoped_info(); }

std::string current_test_full_name()
{
    return test_context().full_name();
}

/** Stringify overloads for common types. */
std::string stringify(bool v) { return v ? "true" : "false"; }
std::string stringify(std::nullptr_t) { return "nullptr"; }
std::string stringify(std::nullopt_t) { return "nullopt"; }

std::string stringify(const char* s)
{
    return s ? std::string("\"") + s + "\"" : std::string{"nullptr"};
}

std::string exception_what()
{
    try {
        throw;
    } catch (const std::exception& e) {
        return e.what();
    } catch (...) {
        return "unknown exception";
    }
}

void record_check(const Result& result, const char* kind, const char* expr, const std::string& message,
                  std::source_location loc)
{
    auto& ctx{test_context()};
    ctx.apply_result(result);
    if (!result.is_ok()) {
        std::string out{tfm::format("[FAIL]: %s:%d: %s(%s)\n%s\n", loc.file_name(), loc.line(), kind, expr, *result.failed_expression)};
        if (!message.empty()) out += message + '\n';
        if (auto context = ctx.render_scoped_info()) out += *context + '\n';
        log(LogLevel::Error, "%s", out);
        return;
    }
    log(LogLevel::All, "[PASS]: %s:%d: %s(%s)\n", loc.file_name(), loc.line(), kind, expr);
}

void record_require(const Result& result, const char* kind, const char* expr, const std::string& message,
                    std::source_location loc)
{
    if (!test_context().on_owner_thread()) {
        record_check(Result::failed(tfm::format("%s used from a child thread; use the CHECK equivalent in child threads.", kind)),
                     kind, expr, {}, loc);
        return;
    }
    record_check(result, kind, expr, message, loc);
    if (!result.is_ok()) throw RequireFailed{};
}

namespace {
std::string test_name(const TestCase& test_case)
{
    if (test_case.suite && test_case.suite[0] != '\0') {
        return std::string{test_case.suite} + "/" + test_case.name;
    }
    return test_case.name;
}

bool glob_match(std::string_view pattern, std::string_view text)
{
    if (pattern == "*") return true;
    const bool any_prefix{pattern.starts_with('*')};
    const bool any_suffix{pattern.ends_with('*')};
    if (any_prefix) pattern.remove_prefix(1);
    if (any_suffix) pattern.remove_suffix(1);
    if (any_prefix && any_suffix) return text.find(pattern) != std::string_view::npos;
    if (any_prefix) return text.ends_with(pattern);
    if (any_suffix) return text.starts_with(pattern);
    return text == pattern;
}

bool matches_token(const TestCase& tc, std::string_view token)
{
    const std::string_view suite{tc.suite};
    const std::string name{tc.name};
    const auto pos = token.find('/');
    if (pos == std::string_view::npos) return (!suite.empty() && glob_match(token, suite)) || glob_match(token, name);
    return !suite.empty() && glob_match(token.substr(0, pos), suite) && glob_match(token.substr(pos + 1), name);
}

bool matches_filter(const TestCase& tc, std::string_view filter)
{
    if (filter.empty()) return true;
    bool has_include{false};
    bool included{false};
    for (const auto piece : std::views::split(filter, ',')) {
        std::string_view token{piece.begin(), piece.end()};
        if (token.empty()) continue;
        if (token.starts_with('!')) {
            token.remove_prefix(1);
            if (token.empty() || matches_token(tc, token)) return false;
            continue;
        }
        has_include = true;
        included = included || matches_token(tc, token);
    }
    return !has_include || included;
}

void list_tests(const std::string_view& filter)
{
    for (const auto& test_case : registry()) {
        if (matches_filter(test_case, filter)) {
            tfm::format(std::cout, "%s\n", test_name(test_case));
        }
    }
}

/** Total run summary, reported separately from the log level */
struct RunSummary {
    int passed{0};
    int failed{0};
    int skipped{0};
    int total_checks{0};
};

/**
 * The final report at the end of test execution that shows number of passed/failed checks.
 *  This is separated from `LogLevel` to match the behavior of Boost.Test.
 * */
enum class ReportLevel {
    Off = 0,
    Show = 1,
    Unknown = 99,
};

enum class ExitStatus {
    Success = 0,
    Failure = 1,
    UnknownArgs = 2,
    MissingValue = 3,
};

struct RuntimeOptions {
    const char* prog{nullptr};
    std::string filter;
    LogLevel log_level{LogLevel::Error};
    ReportLevel show_run_report{ReportLevel::Show};
    bool show_list{false};
    bool show_help{false};
    std::vector<const char*> passthrough;

    void add_filter(std::string_view token)
    {
        if (!filter.empty()) filter += ',';
        filter += token;
    }
};

LogLevel to_log_level(std::string_view s)
{
    if (s == "nothing") return LogLevel::Nothing;
    if (s == "error") return LogLevel::Error;
    if (s == "info") return LogLevel::Info;
    if (s == "test_suite") return LogLevel::TestSuite;
    if (s == "all") return LogLevel::All;
    return LogLevel::Unknown;
}

ReportLevel to_report_level(std::string_view s)
{
    if (s == "no") return ReportLevel::Off;
    if (s == "yes") return ReportLevel::Show;
    return ReportLevel::Unknown;
}

constexpr std::array<std::string_view, 5> FULL_NAMES{"run_test", "log_level", "report_level", "list_content", "help"};
constexpr std::array<std::string_view, 5> ARGS_WITH_VALUES{"--run_test", "-t", "--log_level", "-l", "--report_level"};

/**
 * Expand an unambiguous long option prefix, e.g. "--report=no" => "--report_level=no".
 * This matches `Boost.Test` and usage in the CI and documentation.
 */
std::string expand_long_option(std::string_view arg)
{
    if (!arg.starts_with("--")) return std::string{arg};
    std::string_view prefix{arg.substr(2)};
    prefix = prefix.substr(0, prefix.find('='));
    const auto is_match{[&](std::string_view name) { return name.starts_with(prefix); }};
    if (std::ranges::count_if(FULL_NAMES, is_match) != 1) return std::string{arg};
    return "--" + std::string{*std::ranges::find_if(FULL_NAMES, is_match)} + std::string{arg.substr(2 + prefix.size())};
}

void print_usage(const std::string& prog)
{
    tfm::format(std::cout, "Usage: %s [--run_test|-t <filter[,filter...]>] [--log_level|-l <nothing|error|info|test_suite|all>] [--report_level <no|yes>] [--list_content] [-h|--help] [-- USER_ARGS...]\n"
                           "  filter: [!]<suite> | [!]<case> | [!]<suite>/<case>  (! excludes)\n",
                prog);
}

ExitStatus parse_args(RuntimeOptions& opts, int argc, char** argv)
{
    opts.prog = argv[0];
    for (int i{1}; i < argc; ++i) {
        const std::string expanded{expand_long_option(argv[i])};
        const std::string_view arg{expanded};
        if (arg == "--") {
            for (int j{i + 1}; j < argc; ++j) {
                opts.passthrough.emplace_back(argv[j]);
            }
            break;
        }
        if (arg == "--list_content") {
            opts.show_list = true;
            continue;
        }
        if (arg == "-h" || arg == "--help") {
            opts.show_help = true;
            return ExitStatus::Success;
        }
        std::string_view key{arg};
        std::string_view value;
        if (const auto eq{arg.find('=')}; arg.starts_with("--") && eq != std::string_view::npos) {
            key = arg.substr(0, eq);
            value = arg.substr(eq + 1);
        } else if (std::ranges::find(ARGS_WITH_VALUES, key) != ARGS_WITH_VALUES.end()) {
            if (i + 1 < argc && argv[i + 1][0] != '-') value = argv[++i];
        }
        if (value.empty() && std::ranges::find(ARGS_WITH_VALUES, key) != ARGS_WITH_VALUES.end()) {
            tfm::format(std::cout, "Missing value for argument: %s\n", key);
            opts.show_help = true;
            return ExitStatus::MissingValue;
        }
        if (key == "--run_test" || key == "-t") {
            opts.add_filter(value);
            continue;
        }
        if (key == "--log_level" || key == "-l") {
            const auto log_level{to_log_level(value)};
            if (log_level == LogLevel::Unknown) {
                opts.show_help = true;
                return ExitStatus::UnknownArgs;
            }
            opts.log_level = log_level;
            continue;
        }
        if (key == "--report_level") {
            const auto report_level{to_report_level(value)};
            if (report_level == ReportLevel::Unknown) {
                opts.show_help = true;
                return ExitStatus::UnknownArgs;
            }
            opts.show_run_report = report_level;
            continue;
        }
        tfm::format(std::cout, "Unknown argument: %s\n", argv[i]);
        opts.show_help = true;
        return ExitStatus::UnknownArgs;
    }

    return ExitStatus::Success;
}

ExitStatus run(int argc, char** argv)
{
    RuntimeOptions opts{};
    auto status = parse_args(opts, argc, argv);
    g_executable_path = opts.prog;
    if (const char* env_filter{std::getenv("BOOST_TEST_RUN_FILTERS")}; env_filter && opts.filter.empty()) {
        opts.filter = env_filter;
    }
    // A list of tests may be separated by either `:` or `,`, but filter matching will use only the `,` separator.
    std::ranges::replace(opts.filter, ':', ',');
    if (opts.show_help) {
        print_usage(opts.prog);
        return status;
    }
    if (opts.show_list) {
        list_tests(opts.filter);
        return status;
    }
    g_log_level = opts.log_level;
    g_user_args = std::move(opts.passthrough);
    // Boost.Test BOOST_TEST_RANDOM semantics: "0"/unset => nullopt, "1" => OS entropy, other N => N.
    auto env_random{std::getenv("BOOST_TEST_RANDOM")};
    if (env_random) {
        const std::string_view value{env_random};
        unsigned int seed{0};
        const auto [ptr, err]{std::from_chars(value.data(), value.data() + value.size(), seed)};
        if (err != std::errc{} || ptr != value.data() + value.size()) {
            log(LogLevel::Error, "Malformed BOOST_TEST_RANDOM: %s\n", value);
            return ExitStatus::UnknownArgs;
        }
        if (seed > 0) {
            auto shuf{seed == 1 ? std::random_device{}() : seed};
            log(LogLevel::Error, "Test order shuffled with seed %u\n", shuf);
            std::ranges::shuffle(registry(), std::mt19937{shuf});
        }
    }
    RunSummary summary{};
    int total_matching = 0;
    for (const auto& tc : registry()) {
        if (matches_filter(tc, opts.filter)) ++total_matching;
    }
    log(LogLevel::Error, "Running %d test cases...\n", total_matching);
    for (const auto& test_case : registry()) {
        if (!matches_filter(test_case, opts.filter)) {
            ++summary.skipped;
            continue;
        }
        TestContext ctx{test_name(test_case)};
        log(LogLevel::TestSuite, "Entering %s\n", ctx.full_name());
        try {
            test_case.fn();
        } catch (const RequireFailed&) {
        } catch (const std::exception& e) {
            ctx.exception_occurred();
            log(LogLevel::Error, "EXCEPTION in %s: %s\n", ctx.full_name(), e.what());
        } catch (...) {
            ctx.exception_occurred();
            log(LogLevel::Error, "EXCEPTION in %s: %s\n", ctx.full_name(), "unknown exception");
        }
        const auto stats = ctx.stats();
        summary.total_checks += stats.checks;
        if (ctx.passed()) {
            ++summary.passed;
            log(LogLevel::Info, "[ OK ] %s (%d checks)\n", ctx.full_name(), stats.checks);
        } else {
            ++summary.failed;
            log(LogLevel::Error, "[FAIL] %s (%d/%d checks failed)\n",
                ctx.full_name(), stats.failed_checks, stats.checks);
        }
    }
    const int total_tests = summary.passed + summary.failed + summary.skipped;
    if (opts.show_run_report == ReportLevel::Show) {
        tfm::format(std::cout, "\n%d tests: %d passed, %d failed, %d skipped (%d checks)\n",
                    total_tests,
                    summary.passed, summary.failed, summary.skipped,
                    summary.total_checks);
    }
    /** When a filter matches nothing, emit the marker line ctest looks for
     * via SKIP_REGULAR_EXPRESSION so the test is reported as SKIP, not PASS. */
    if (!opts.filter.empty() && summary.passed + summary.failed == 0) {
        tfm::format(std::cout, "no test cases matching filter\n");
        return ExitStatus::Failure;
    }
    return summary.failed == 0 ? ExitStatus::Success : ExitStatus::Failure;
}
} // namespace

} // namespace framework

int main(int argc, char** argv)
{
    return static_cast<int>(::framework::run(argc, argv));
}
