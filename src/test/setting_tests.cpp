// Copyright (c) 2025 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <common/args.h>
#include <common/setting.h>
#include <test/util/common.h>
#include <test/util/setup_common.h>
#include <tinyformat.h>
#include <univalue.h>
#include <util/fs.h>
#include <util/string.h>

#include <boost/test/unit_test.hpp>
#include <cstdint>
#include <exception>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

using common::Disabled;
using common::Enabled;
using common::Setting;
using common::SettingOptions;
using common::SettingsValue;
using common::Unset;

template <typename T>
class SettingTest
{
public:
    using S = Setting<"-s", T, SettingOptions{.legacy = true}, "help">;

    SettingTest()
    {
        S::Register(m_args);
    }

    SettingTest& AddArg(std::string arg)
    {
        m_argv.push_back(std::move(arg));
        return *this;
    }

    SettingTest& Parse()
    {
        std::vector<const char*> argv;
        argv.reserve(m_argv.size());
        for (const auto& arg : m_argv) argv.push_back(arg.c_str());
        std::string error;
        bool result = m_args.ParseParameters(argv.size(), argv.data(), error);
        BOOST_CHECK_EQUAL(result, true);
        BOOST_CHECK_EQUAL(error, "");
        return *this;
    }

    SettingTest& Force(const std::string& name, const SettingsValue& value)
    {
        m_args.LockSettings([&](common::Settings& s) { s.forced_settings[name] = value; });
        return *this;
    }

    T Get()
    {
        return S::Get(m_args);
    }

    SettingsValue Value()
    {
        return S::Value(m_args);
    }

private:
    ArgsManager m_args;
    std::vector<std::string> m_argv{"unused"};
};

BOOST_FIXTURE_TEST_SUITE(setting_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(GetOptional)
{
    BOOST_CHECK_EQUAL(SettingTest<std::optional<int>>{}.Parse().Get(), std::nullopt);
    BOOST_CHECK_EQUAL(SettingTest<std::optional<int>>{}.AddArg("-s=3").Parse().Get(), 3);
    BOOST_CHECK_EQUAL(SettingTest<std::optional<int>>{}.AddArg("-s=3").Parse().Value().write(), "\"3\"");
    BOOST_CHECK_EQUAL(SettingTest<std::optional<int>>{}.AddArg("-nos=1").Parse().Get(), 0);
    BOOST_CHECK_EQUAL(SettingTest<std::optional<int>>{}.AddArg("-nos").Parse().Get(), 0);

    BOOST_CHECK(!SettingTest<std::optional<Enabled>>{}.Parse().Get());
    BOOST_CHECK(!SettingTest<std::optional<Enabled>>{}.AddArg("-s=3").Parse().Get());
    BOOST_CHECK(!SettingTest<std::optional<Enabled>>{}.AddArg("-nos=1").Parse().Get());
    BOOST_CHECK(!SettingTest<std::optional<Enabled>>{}.AddArg("-nos").Parse().Get());
    BOOST_CHECK(SettingTest<std::optional<Enabled>>{}.AddArg("-s").Force("s", true).Get());

    BOOST_CHECK(!SettingTest<std::optional<Disabled>>{}.Parse().Get());
    BOOST_CHECK(!SettingTest<std::optional<Disabled>>{}.AddArg("-s=3").Parse().Get());
    BOOST_CHECK(SettingTest<std::optional<Disabled>>{}.AddArg("-nos=1").Parse().Get());
    BOOST_CHECK(SettingTest<std::optional<Disabled>>{}.AddArg("-nos").Parse().Get());

    BOOST_CHECK(SettingTest<std::optional<Unset>>{}.Parse().Get());
    BOOST_CHECK(!SettingTest<std::optional<Unset>>{}.AddArg("-s=3").Parse().Get());
    BOOST_CHECK(!SettingTest<std::optional<Unset>>{}.AddArg("-nos=1").Parse().Get());
    BOOST_CHECK(!SettingTest<std::optional<Unset>>{}.AddArg("-nos").Parse().Get());
}

BOOST_AUTO_TEST_CASE(FormatHelp)
{
    using S1 = Setting<"-s", int, SettingOptions{.legacy = true}, "help args(%i, %i)">::HelpArgs<10, 20>;
    BOOST_CHECK_EQUAL(S1::Help(), "help args(10, 20)");

    using S2 = Setting<"-s", int, SettingOptions{.legacy = true}, "help default=%i arg=%i">
        ::Default<10>
        ::HelpFn<[](const auto& help, const auto& arg) { return help.Format(help.DefaultValue(), arg); }>;
    BOOST_CHECK_EQUAL(S2::Help(20), "help default=10 arg=20");
}

//! Format a retrieved setting value as a string, so values of any type can be
//! compared and printed.
template <typename T>
std::string FormatValue(const T& value)
{
    if constexpr (std::is_same_v<T, bool>) {
        return value ? "true" : "false";
    } else if constexpr (std::is_integral_v<T>) {
        // Format with tinyformat so 8-bit integers are printed as numbers.
        return strprintf("%d", value);
    } else if constexpr (std::is_same_v<T, std::string>) {
        return "\"" + value + "\"";
    } else if constexpr (std::is_same_v<T, fs::path>) {
        return "path(" + fs::PathToString(value) + ")";
    } else if constexpr (requires { value.has_value(); }) {
        return value ? FormatValue(*value) : "nullopt";
    } else {
        std::string result{"["};
        for (const auto& elem : value) result += FormatValue(elem) + ",";
        return result + "]";
    }
}

//! Call a function retrieving a setting and return a string describing the
//! value it returned or the exception it threw.
std::string Retrieve(const auto& fn)
{
    try {
        return FormatValue(fn());
    } catch (const std::exception& e) {
        return std::string{"exception("} + e.what() + ")";
    }
}

//! Legacy setting with the given type.
template <typename T>
using Legacy = Setting<"-s", T, SettingOptions{.legacy = true}>;

//! Check that retrieving a legacy setting through the Setting class gives the
//! same result as retrieving it through the corresponding ArgsManager method,
//! for every type and every form of retrieval.
void CheckSameAsArgsManager(const ArgsManager& args, const std::string& desc)
{
    auto check{[&](const char* what, const std::string& setting, const std::string& argsman) {
        BOOST_CHECK_MESSAGE(setting == argsman, strprintf("%s: %s: Setting returned %s, ArgsManager returned %s", desc, what, setting, argsman));
    }};
#define CHECK_SAME(setting_expr, argsman_expr) \
    check(#argsman_expr, Retrieve([&] { return setting_expr; }), Retrieve([&] { return argsman_expr; }))

    CHECK_SAME(Legacy<std::string>::Get(args), args.GetArg("-s", ""));
    CHECK_SAME(Legacy<std::string>::Get(args, "default"), args.GetArg("-s", "default"));
    CHECK_SAME(Legacy<std::optional<std::string>>::Get(args), args.GetArg("-s"));
    CHECK_SAME(Legacy<std::optional<std::string>>::Get(args, "default"), args.GetArg("-s", "default"));

    CHECK_SAME(Legacy<int64_t>::Get(args), args.GetIntArg("-s", 0));
    CHECK_SAME(Legacy<int64_t>::Get(args, 7), args.GetIntArg("-s", 7));
    CHECK_SAME(Legacy<std::optional<int64_t>>::Get(args), args.GetIntArg("-s"));
    CHECK_SAME(Legacy<std::optional<int64_t>>::Get(args, 7), args.GetIntArg("-s", 7));

    CHECK_SAME(Legacy<int>::Get(args), args.GetArg<int>("-s", 0));
    CHECK_SAME(Legacy<std::optional<int>>::Get(args), args.GetArg<int>("-s"));
    CHECK_SAME(Legacy<uint8_t>::Get(args, uint8_t{7}), args.GetArg<uint8_t>("-s", uint8_t{7}));
    CHECK_SAME(Legacy<std::optional<uint16_t>>::Get(args), args.GetArg<uint16_t>("-s"));

    CHECK_SAME(Legacy<bool>::Get(args), args.GetBoolArg("-s", false));
    CHECK_SAME(Legacy<bool>::Get(args, true), args.GetBoolArg("-s", true));
    CHECK_SAME(Legacy<std::optional<bool>>::Get(args), args.GetBoolArg("-s"));
    CHECK_SAME(Legacy<std::optional<bool>>::Get(args, true), args.GetBoolArg("-s", true));

    CHECK_SAME(Legacy<fs::path>::Get(args), args.GetPathArg("-s"));
    CHECK_SAME(Legacy<fs::path>::Get(args, fs::path{"default"}), args.GetPathArg("-s", "default"));

    CHECK_SAME(Legacy<std::vector<std::string>>::Get(args), args.GetArgs("-s"));

    CHECK_SAME(!Legacy<Unset>::Value(args).isNull(), args.IsArgSet("-s"));
    CHECK_SAME(Legacy<Unset>::Value(args).isFalse(), args.IsArgNegated("-s"));

    // The As<> accessor retrieves the same values as a setting declared with
    // the type.
    CHECK_SAME(Legacy<std::vector<std::string>>::As<std::string>::Get(args, "default"), args.GetArg("-s", "default"));
    CHECK_SAME(Legacy<std::string>::As<bool>::Get(args), args.GetBoolArg("-s", false));
    CHECK_SAME(Legacy<std::string>::As<std::optional<int64_t>>::Get(args), args.GetIntArg("-s"));
#undef CHECK_SAME
}

// Check that legacy settings are retrieved identically through the Setting
// class and through ArgsManager methods, so replacing ArgsManager calls with
// Setting calls does not change behavior.
BOOST_AUTO_TEST_CASE(LegacySameAsArgsManager)
{
    // Command line arguments.
    const std::vector<std::vector<std::string>> command_lines{
        {},
        {"-s"},
        {"-s="},
        {"-s=0"},
        {"-s=1"},
        {"-s=2"},
        {"-s=-3"},
        {"-s=99999999999"},
        {"-s=abc"},
        {"-s=1abc"},
        {"-s=true"},
        {"-s=yes"},
        {"-s=dir/file"},
        {"-s=dir/"},
        {"-nos"},
        {"-nos=0"},
        {"-nos=1"},
        {"-nos=abc"},
        {"-s=a", "-s=b"},
        {"-s=1", "-s=0"},
        {"-s=a", "-nos"},
        {"-s=a", "-nos", "-s=b"},
        {"-nos", "-s=a", "-s="},
    };
    for (const auto& command_line : command_lines) {
        ArgsManager args;
        Legacy<std::string>::Register(args);
        std::vector<const char*> argv{"unused"};
        for (const auto& arg : command_line) argv.push_back(arg.c_str());
        std::string error;
        BOOST_REQUIRE(args.ParseParameters(argv.size(), argv.data(), error));
        CheckSameAsArgsManager(args, "command line " + util::Join(command_line, " "));
    }

    // Values of every JSON type, which can be present in settings.json files.
    for (const char* json : {
             "null", "true", "false", "0", "1", "5", "-5", "1.5", "99999999999",
             R"("")", R"("0")", R"("1")", R"("abc")", R"("dir/file")",
             "[]", "[null]", "[5]", "[true, false]", R"(["a", "b"])", R"([null, "a"])", R"(["a", 5])", R"([["a"]])",
             "{}", R"({"a": "b"})"}) {
        SettingsValue value;
        BOOST_REQUIRE(value.read(json));
        ArgsManager args;
        Legacy<std::string>::Register(args);
        args.LockSettings([&](common::Settings& settings) { settings.rw_settings["s"] = value; });
        CheckSameAsArgsManager(args, strprintf("settings.json value %s", json));
    }
}

BOOST_AUTO_TEST_SUITE_END()
