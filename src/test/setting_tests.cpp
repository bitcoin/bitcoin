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
#include <sstream>
#include <stdexcept>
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

//! Checked setting with the given type: a setting declared without the legacy
//! option, whose values are checked when they are parsed.
template <typename T>
using Checked = Setting<"-s", T>;

//! Register setting S, read an optional configuration file and parse a command
//! line, then return a string describing the value that S::Get() returns, the
//! parse error, or the exception thrown.
template <typename S>
std::string ParseAndGet(const std::vector<std::string>& command_line, const std::string& config = "")
{
    struct TestArgsManager : ArgsManager {
        using ArgsManager::ReadConfigStream;
    };
    TestArgsManager args;
    S::Register(args);
    std::string error;
    if (!config.empty()) {
        std::istringstream stream{config};
        if (!args.ReadConfigStream(stream, "file", error)) return "error(" + error + ")";
    }
    std::vector<const char*> argv{"unused"};
    for (const auto& arg : command_line) argv.push_back(arg.c_str());
    if (!args.ParseParameters(argv.size(), argv.data(), error)) return "error(" + error + ")";
    return Retrieve([&] { return S::Get(args); });
}

// Check which syntax each type of checked setting accepts, and what value is
// retrieved for it.
BOOST_AUTO_TEST_CASE(CheckedSyntax)
{
    // bool settings accept -s, -s=0, -s=1, and negation.
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<bool>>({}), "false");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<bool>>({"-s"}), "true");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<bool>>({"-s=1"}), "true");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<bool>>({"-s=0"}), "false");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<bool>>({"-nos"}), "false");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<bool>>({"-nos=1"}), "false");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<bool>>({"-nos=0"}), "error(Cannot negate -s at the same time as setting a value ('0').)");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<bool>>({"-s=2"}), "error(Cannot set -s value to '2'. It must be set to 0 or 1.)");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<bool>>({"-s=true"}), "error(Cannot set -s value to 'true'. It must be set to 0 or 1.)");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<bool>>({"-s=yes"}), "error(Cannot set -s value to 'yes'. It must be set to 0 or 1.)");
    // Later values override earlier ones.
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<bool>>({"-s=1", "-s=0"}), "false");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<bool>>({"-nos", "-s"}), "true");

    // Integer settings require an integer value in the range of the type.
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<int64_t>>({}), "0");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<int64_t>>({"-s=5"}), "5");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<int64_t>>({"-s=-5"}), "-5");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<int64_t>>({"-s=99999999999"}), "99999999999");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<int64_t>>({"-nos"}), "0");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<int64_t>>({"-s"}), "error(Cannot set -s with no value. Please specify value with -s=value. It must be set to an integer.)");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<int64_t>>({"-s=abc"}), "error(Cannot set -s value to 'abc'. It must be set to an integer.)");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<int64_t>>({"-s=5abc"}), "error(Cannot set -s value to '5abc'. It must be set to an integer.)");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<int64_t>>({"-s=1.5"}), "error(Cannot set -s value to '1.5'. It must be set to an integer.)");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<uint8_t>>({"-s=255"}), "255");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<uint8_t>>({"-s=256"}), "error(Cannot set -s value to '256'. It must be set to an integer.)");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<uint8_t>>({"-s=-1"}), "error(Cannot set -s value to '-1'. It must be set to an integer.)");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<int>>({"-s=99999999999"}), "error(Cannot set -s value to '99999999999'. It must be set to an integer.)");

    // String settings require a value and accept any value.
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<std::string>>({}), "\"\"");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<std::string>>({"-s=abc"}), "\"abc\"");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<std::string>>({"-s=0"}), "\"0\"");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<std::string>>({"-nos"}), "\"\"");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<std::string>>({"-s"}), "error(Cannot set -s with no value. Please specify value with -s=value. It must be set to a string.)");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<std::string>>({"-nos=abc"}), "error(Cannot negate -s at the same time as setting a value ('abc').)");

    // Path settings are normalized like legacy path settings.
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<fs::path>>({}), "path()");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<fs::path>>({"-s=dir/file"}), "path(" + fs::PathToString(fs::path{"dir"} / "file") + ")");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<fs::path>>({"-s=dir/"}), "path(dir)");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<fs::path>>({"-nos"}), "path()");

    // std::optional settings accept the same syntax as the wrapped type and
    // are nullopt when the setting is not specified.
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<std::optional<bool>>>({}), "nullopt");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<std::optional<bool>>>({"-s"}), "true");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<std::optional<bool>>>({"-nos"}), "false");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<std::optional<int64_t>>>({}), "nullopt");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<std::optional<int64_t>>>({"-s=5"}), "5");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<std::optional<int64_t>>>({"-nos"}), "0");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<std::optional<int64_t>>>({"-s=abc"}), "error(Cannot set -s value to 'abc'. It must be set to an integer.)");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<std::optional<std::string>>>({}), "nullopt");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<std::optional<std::string>>>({"-nos"}), "\"\"");

    // Negation can be disallowed.
    using NoNegation = Setting<"-s", int64_t, SettingOptions{.allow_disabled = false}>;
    BOOST_CHECK_EQUAL(ParseAndGet<NoNegation>({"-s=5"}), "5");
    BOOST_CHECK_EQUAL(ParseAndGet<NoNegation>({"-nos"}), "error(Negating of -s is meaningless and therefore forbidden)");
}

// Check that an empty value unsets a checked setting, so it is retrieved as if
// it was not specified, and that this overrides lower priority values.
BOOST_AUTO_TEST_CASE(CheckedUnset)
{
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<bool>>({"-s="}), "false");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<int64_t>>({"-s="}), "0");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<std::string>>({"-s="}), "\"\"");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<std::optional<int64_t>>>({"-s="}), "nullopt");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<std::optional<std::string>>>({"-s="}), "nullopt");

    // The default value is returned for a setting which is unset.
    using WithDefault = Setting<"-s", int64_t, SettingOptions{}, "help (default: %d)">::Default<7>;
    BOOST_CHECK_EQUAL(ParseAndGet<WithDefault>({}), "7");
    BOOST_CHECK_EQUAL(ParseAndGet<WithDefault>({"-s="}), "7");
    BOOST_CHECK_EQUAL(ParseAndGet<WithDefault>({"-s=5"}), "5");
    BOOST_CHECK_EQUAL(ParseAndGet<WithDefault>({"-nos"}), "0");

    // An empty value overrides earlier values and the configuration file.
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<std::optional<int64_t>>>({"-s=5", "-s="}), "nullopt");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<std::optional<int64_t>>>({"-s=", "-s=5"}), "5");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<std::optional<int64_t>>>({}, "s=5\n"), "5");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<std::optional<int64_t>>>({"-s="}, "s=5\n"), "nullopt");
    BOOST_CHECK_EQUAL(ParseAndGet<WithDefault>({"-s="}, "s=5\n"), "7");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<std::optional<int64_t>>>({}, "s=\n"), "nullopt");
}

// Check that values of checked settings in configuration files are checked
// like command line values.
BOOST_AUTO_TEST_CASE(CheckedConfig)
{
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<bool>>({}, "s=1\n"), "true");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<bool>>({}, "nos=1\n"), "false");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<bool>>({}, "s=yes\n"), "error(Cannot set -s value to 'yes'. It must be set to 0 or 1.)");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<int64_t>>({}, "s=abc\n"), "error(Cannot set -s value to 'abc'. It must be set to an integer.)");
    // The command line overrides the configuration file.
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<int64_t>>({"-s=6"}, "s=5\n"), "6");

    // A checked setting can only be assigned once in a section of the
    // configuration file. Legacy settings ignore assignments after the first.
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<int64_t>>({}, "s=5\ns=6\n"), "error(Multiple values specified for -s in same section of config file.)");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<int64_t>>({}, "s=5\ns=5\n"), "error(Multiple values specified for -s in same section of config file.)");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<int64_t>>({}, "s=5\nnos=1\n"), "error(Multiple values specified for -s in same section of config file.)");
    BOOST_CHECK_EQUAL(ParseAndGet<Checked<int64_t>>({}, "s=5\n[main]\ns=6\n"), "5");
    BOOST_CHECK_EQUAL(ParseAndGet<Legacy<int64_t>>({}, "s=5\ns=6\n"), "5");
}

// Check retrieval of checked settings whose stored values did not come from
// the command line or a configuration file.
BOOST_AUTO_TEST_CASE(CheckedStoredValues)
{
    // Values from the settings.json file are stored without being parsed. They
    // are retrieved if they have the right JSON type, or are strings that
    // would be valid on the command line, and are an error otherwise.
    auto get_json{[](const char* json, const auto& get) {
        SettingsValue value;
        BOOST_REQUIRE(value.read(json));
        ArgsManager args;
        Checked<std::optional<std::string>>::Register(args);
        args.LockSettings([&](common::Settings& settings) { settings.rw_settings["s"] = value; });
        return Retrieve([&] { return get(args); });
    }};
    auto get_bool{[](const ArgsManager& args) { return Checked<bool>::Get(args); }};
    auto get_int{[](const ArgsManager& args) { return Checked<std::optional<int64_t>>::Get(args); }};
    auto get_uint8{[](const ArgsManager& args) { return Checked<uint8_t>::Get(args); }};
    auto get_str{[](const ArgsManager& args) { return Checked<std::optional<std::string>>::Get(args); }};
    BOOST_CHECK_EQUAL(get_json("true", get_bool), "true");
    BOOST_CHECK_EQUAL(get_json("false", get_bool), "false");
    BOOST_CHECK_EQUAL(get_json("null", get_bool), "false");
    BOOST_CHECK_EQUAL(get_json("1", get_bool), "exception(Invalid value 1 for setting -s. It must be set to 0 or 1.)");
    BOOST_CHECK_EQUAL(get_json(R"("1")", get_bool), "true");
    BOOST_CHECK_EQUAL(get_json(R"("0")", get_bool), "false");
    BOOST_CHECK_EQUAL(get_json(R"("yes")", get_bool), "exception(Invalid value \"yes\" for setting -s. It must be set to 0 or 1.)");
    BOOST_CHECK_EQUAL(get_json(R"("")", get_bool), "exception(Invalid value \"\" for setting -s. It must be set to 0 or 1.)");
    BOOST_CHECK_EQUAL(get_json("5", get_int), "5");
    BOOST_CHECK_EQUAL(get_json("false", get_int), "0");
    BOOST_CHECK_EQUAL(get_json("null", get_int), "nullopt");
    BOOST_CHECK_EQUAL(get_json("true", get_int), "exception(Invalid value true for setting -s. It must be set to an integer.)");
    BOOST_CHECK_EQUAL(get_json("1.5", get_int), "exception(Invalid value 1.5 for setting -s. It must be set to an integer.)");
    BOOST_CHECK_EQUAL(get_json(R"("5")", get_int), "5");
    BOOST_CHECK_EQUAL(get_json(R"("abc")", get_int), "exception(Invalid value \"abc\" for setting -s. It must be set to an integer.)");
    BOOST_CHECK_EQUAL(get_json("255", get_uint8), "255");
    BOOST_CHECK_EQUAL(get_json("256", get_uint8), "exception(Invalid value 256 for setting -s. It must be set to an integer.)");
    BOOST_CHECK_EQUAL(get_json(R"("abc")", get_str), "\"abc\"");
    // An empty string in the settings file is an empty string, not an unset
    // setting like an empty value on the command line.
    BOOST_CHECK_EQUAL(get_json(R"("")", get_str), "\"\"");
    BOOST_CHECK_EQUAL(get_json("null", get_str), "nullopt");
    BOOST_CHECK_EQUAL(get_json("5", get_str), "exception(Invalid value 5 for setting -s. It must be set to a string.)");

    // Values written to a settings.json file and read back are retrieved the
    // same way.
    {
        ArgsManager args;
        args.ForceSetArg("-datadir", fs::PathToString(m_path_root));
        args.LockSettings([&](common::Settings& settings) {
            settings.rw_settings["flag"] = true;
            settings.rw_settings["number"] = 5;
            settings.rw_settings["text"] = "abc";
        });
        BOOST_CHECK(args.WriteSettingsFile());
    }
    {
        using Flag = Setting<"-flag", bool>;
        using Number = Setting<"-number", int64_t>;
        using Text = Setting<"-text", std::string>;
        ArgsManager args;
        Flag::Register(args);
        Number::Register(args);
        Text::Register(args);
        args.ForceSetArg("-datadir", fs::PathToString(m_path_root));
        BOOST_CHECK(args.ReadSettingsFile());
        BOOST_CHECK_EQUAL(Flag::Get(args), true);
        BOOST_CHECK_EQUAL(Number::Get(args), 5);
        BOOST_CHECK_EQUAL(Text::Get(args), "abc");
    }

    // Reading a settings.json file with a value that is not valid for a
    // registered checked setting fails, so the error is reported at startup.
    {
        using Number = Setting<"-number", int64_t>;
        using Flag = Setting<"-flag", bool>;
        ArgsManager args;
        Number::Register(args);
        Flag::Register(args);
        args.ForceSetArg("-datadir", fs::PathToString(m_path_root));
        args.LockSettings([&](common::Settings& settings) {
            settings.rw_settings["number"] = "abc";
            settings.rw_settings["flag"] = 5;
        });
        BOOST_CHECK(args.WriteSettingsFile());
        std::vector<std::string> errors;
        BOOST_CHECK(!args.ReadSettingsFile(&errors));
        BOOST_REQUIRE_EQUAL(errors.size(), 2U);
        BOOST_CHECK(errors[0].starts_with("Invalid value 5 for setting flag in settings file"));
        BOOST_CHECK(errors[0].ends_with("It must be set to 0 or 1."));
        BOOST_CHECK(errors[1].starts_with("Invalid value \"abc\" for setting number in settings file"));
        BOOST_CHECK(errors[1].ends_with("It must be set to an integer."));
    }

    // Strings that code sets with ForceSetArg and SoftSetArg are parsed like
    // command line values.
    {
        ArgsManager args;
        Checked<bool>::Register(args);
        args.ForceSetArg("-s", "1");
        BOOST_CHECK_EQUAL(Checked<bool>::Value(args).write(), "true");
        BOOST_CHECK_EQUAL(Checked<bool>::Get(args), true);
        args.ForceSetArg("-s", "0");
        BOOST_CHECK_EQUAL(Checked<bool>::Get(args), false);
        BOOST_CHECK_EXCEPTION(args.ForceSetArg("-s", "yes"), std::logic_error, HasReason("Bug: Can't set -s to 'yes'. Cannot set -s value to 'yes'. It must be set to 0 or 1."));
    }
    {
        ArgsManager args;
        Checked<bool>::Register(args);
        BOOST_CHECK(args.SoftSetBoolArg("-s", true));
        BOOST_CHECK_EQUAL(Checked<bool>::Get(args), true);
        BOOST_CHECK(!args.SoftSetBoolArg("-s", false));
        BOOST_CHECK_EQUAL(Checked<bool>::Get(args), true);
    }
    {
        ArgsManager args;
        Checked<int64_t>::Register(args);
        BOOST_CHECK(args.SoftSetArg("-s", "5"));
        BOOST_CHECK_EQUAL(Checked<int64_t>::Get(args), 5);
    }

    // ArgsManager methods can be called for checked settings, and convert
    // the stored values like they convert values of legacy settings.
    {
        ArgsManager args;
        Checked<bool>::Register(args);
        const char* argv[]{"unused", "-s"};
        std::string error;
        BOOST_REQUIRE(args.ParseParameters(2, argv, error));
        BOOST_CHECK_EQUAL(args.GetBoolArg("-s", false), true);
        BOOST_CHECK_EQUAL(args.GetArg("-s", ""), "1");
        BOOST_CHECK(args.IsArgSet("-s"));
    }
}

// Check that a legacy setting is not affected by checks, and accepts the same
// values as a setting registered with ArgsManager::AddArg.
BOOST_AUTO_TEST_CASE(LegacyNotChecked)
{
    BOOST_CHECK_EQUAL(ParseAndGet<Legacy<bool>>({"-s=yes"}), "false");
    BOOST_CHECK_EQUAL(ParseAndGet<Legacy<bool>>({"-nos=0"}), "true");
    BOOST_CHECK_EQUAL(ParseAndGet<Legacy<int64_t>>({"-s=abc"}), "0");
    BOOST_CHECK_EQUAL(ParseAndGet<Legacy<std::string>>({"-s"}), "\"\"");
    BOOST_CHECK_EQUAL(ParseAndGet<Legacy<std::optional<std::string>>>({"-s="}), "\"\"");
}

BOOST_AUTO_TEST_SUITE_END()
