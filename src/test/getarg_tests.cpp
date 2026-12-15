// Copyright (c) 2012-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <common/args.h>
#include <common/settings.h>
#include <logging.h>
#include <test/getarg_tests_settings.h>
#include <test/util/common.h>
#include <test/util/setup_common.h>
#include <univalue.h>
#include <util/strencodings.h>

#include <limits>
#include <string>
#include <utility>
#include <vector>

#include <boost/test/unit_test.hpp>

using util::SplitString;

BOOST_FIXTURE_TEST_SUITE(getarg_tests, BasicTestingSetup)

void ResetArgs(ArgsManager& local_args, const std::string& strArg)
{
    std::vector<std::string> vecArg;
    if (strArg.size()) {
        vecArg = SplitString(strArg, ' ');
    }

    // Insert dummy executable name:
    vecArg.insert(vecArg.begin(), "testbitcoin");

    // Convert to char*:
    std::vector<const char*> vecChar;
    vecChar.reserve(vecArg.size());
    for (const std::string& s : vecArg)
        vecChar.push_back(s.c_str());

    std::string error;
    BOOST_CHECK(local_args.ParseParameters(vecChar.size(), vecChar.data(), error));
}

void SetupArgs(ArgsManager& local_args, const std::vector<std::pair<std::string, unsigned int>>& args)
{
    for (const auto& arg : args) {
        local_args.AddArg(arg.first, "", arg.second, OptionsCategory::OPTIONS);
    }
}

// Test behavior of GetArg functions when string, integer, and boolean types
// are specified in the settings.json file. GetArg functions are convenience
// functions. The GetSetting method can always be used instead of GetArg
// methods to retrieve original values, and there's not always an objective
// answer to what GetArg behavior is best in every case. This test makes sure
// there's test coverage for whatever the current behavior is, so it's not
// broken or changed unintentionally.
BOOST_AUTO_TEST_CASE(setting_args)
{
    ArgsManager args;
    SetupArgs(args, {{"-foo", ArgsManager::ALLOW_ANY}});

    auto set_foo = [&](const common::SettingsValue& value) {
      args.LockSettings([&](common::Settings& settings) {
        settings.rw_settings["foo"] = value;
      });
    };

    set_foo("str");
    BOOST_CHECK_EQUAL(args.GetSetting("foo").write(), "\"str\"");
    BOOST_CHECK_EQUAL(settings::Foo::Get(args, "default"), "str");
    BOOST_CHECK_EQUAL(settings::Foo::As<int64_t>::Get(args, 100), 0);
    BOOST_CHECK_EQUAL(settings::Foo::As<bool>::Get(args, true), false);
    BOOST_CHECK_EQUAL(settings::Foo::As<bool>::Get(args, false), false);

    set_foo("99");
    BOOST_CHECK_EQUAL(args.GetSetting("foo").write(), "\"99\"");
    BOOST_CHECK_EQUAL(settings::Foo::Get(args, "default"), "99");
    BOOST_CHECK_EQUAL(settings::Foo::As<int64_t>::Get(args, 100), 99);
    BOOST_CHECK_EQUAL(settings::Foo::As<bool>::Get(args, true), true);
    BOOST_CHECK_EQUAL(settings::Foo::As<bool>::Get(args, false), true);

    set_foo("3.25");
    BOOST_CHECK_EQUAL(args.GetSetting("foo").write(), "\"3.25\"");
    BOOST_CHECK_EQUAL(settings::Foo::Get(args, "default"), "3.25");
    BOOST_CHECK_EQUAL(settings::Foo::As<int64_t>::Get(args, 100), 3);
    BOOST_CHECK_EQUAL(settings::Foo::As<bool>::Get(args, true), true);
    BOOST_CHECK_EQUAL(settings::Foo::As<bool>::Get(args, false), true);

    set_foo("0");
    BOOST_CHECK_EQUAL(args.GetSetting("foo").write(), "\"0\"");
    BOOST_CHECK_EQUAL(settings::Foo::Get(args, "default"), "0");
    BOOST_CHECK_EQUAL(settings::Foo::As<int64_t>::Get(args, 100), 0);
    BOOST_CHECK_EQUAL(settings::Foo::As<bool>::Get(args, true), false);
    BOOST_CHECK_EQUAL(settings::Foo::As<bool>::Get(args, false), false);

    set_foo("");
    BOOST_CHECK_EQUAL(args.GetSetting("foo").write(), "\"\"");
    BOOST_CHECK_EQUAL(settings::Foo::Get(args, "default"), "");
    BOOST_CHECK_EQUAL(settings::Foo::As<int64_t>::Get(args, 100), 0);
    BOOST_CHECK_EQUAL(settings::Foo::As<bool>::Get(args, true), true);
    BOOST_CHECK_EQUAL(settings::Foo::As<bool>::Get(args, false), true);

    set_foo(99);
    BOOST_CHECK_EQUAL(args.GetSetting("foo").write(), "99");
    BOOST_CHECK_EQUAL(settings::Foo::Get(args, "default"), "99");
    BOOST_CHECK_EQUAL(settings::Foo::As<int64_t>::Get(args, 100), 99);
    BOOST_CHECK_THROW(settings::Foo::As<bool>::Get(args, true), std::runtime_error);
    BOOST_CHECK_THROW(settings::Foo::As<bool>::Get(args, false), std::runtime_error);

    set_foo(3.25);
    BOOST_CHECK_EQUAL(args.GetSetting("foo").write(), "3.25");
    BOOST_CHECK_EQUAL(settings::Foo::Get(args, "default"), "3.25");
    BOOST_CHECK_THROW(settings::Foo::As<int64_t>::Get(args, 100), std::runtime_error);
    BOOST_CHECK_THROW(settings::Foo::As<bool>::Get(args, true), std::runtime_error);
    BOOST_CHECK_THROW(settings::Foo::As<bool>::Get(args, false), std::runtime_error);

    set_foo(0);
    BOOST_CHECK_EQUAL(args.GetSetting("foo").write(), "0");
    BOOST_CHECK_EQUAL(settings::Foo::Get(args, "default"), "0");
    BOOST_CHECK_EQUAL(settings::Foo::As<int64_t>::Get(args, 100), 0);
    BOOST_CHECK_THROW(settings::Foo::As<bool>::Get(args, true), std::runtime_error);
    BOOST_CHECK_THROW(settings::Foo::As<bool>::Get(args, false), std::runtime_error);

    set_foo(true);
    BOOST_CHECK_EQUAL(args.GetSetting("foo").write(), "true");
    BOOST_CHECK_EQUAL(settings::Foo::Get(args, "default"), "1");
    BOOST_CHECK_EQUAL(settings::Foo::As<int64_t>::Get(args, 100), 1);
    BOOST_CHECK_EQUAL(settings::Foo::As<bool>::Get(args, true), true);
    BOOST_CHECK_EQUAL(settings::Foo::As<bool>::Get(args, false), true);

    set_foo(false);
    BOOST_CHECK_EQUAL(args.GetSetting("foo").write(), "false");
    BOOST_CHECK_EQUAL(settings::Foo::Get(args, "default"), "0");
    BOOST_CHECK_EQUAL(settings::Foo::As<int64_t>::Get(args, 100), 0);
    BOOST_CHECK_EQUAL(settings::Foo::As<bool>::Get(args, true), false);
    BOOST_CHECK_EQUAL(settings::Foo::As<bool>::Get(args, false), false);

    set_foo(UniValue::VOBJ);
    BOOST_CHECK_EQUAL(args.GetSetting("foo").write(), "{}");
    BOOST_CHECK_THROW(settings::Foo::Get(args, "default"), std::runtime_error);
    BOOST_CHECK_THROW(settings::Foo::As<int64_t>::Get(args, 100), std::runtime_error);
    BOOST_CHECK_THROW(settings::Foo::As<bool>::Get(args, true), std::runtime_error);
    BOOST_CHECK_THROW(settings::Foo::As<bool>::Get(args, false), std::runtime_error);

    set_foo(UniValue::VARR);
    BOOST_CHECK_EQUAL(args.GetSetting("foo").write(), "[]");
    BOOST_CHECK_THROW(settings::Foo::Get(args, "default"), std::runtime_error);
    BOOST_CHECK_THROW(settings::Foo::As<int64_t>::Get(args, 100), std::runtime_error);
    BOOST_CHECK_THROW(settings::Foo::As<bool>::Get(args, true), std::runtime_error);
    BOOST_CHECK_THROW(settings::Foo::As<bool>::Get(args, false), std::runtime_error);

    set_foo(UniValue::VNULL);
    BOOST_CHECK_EQUAL(args.GetSetting("foo").write(), "null");
    BOOST_CHECK_EQUAL(settings::Foo::Get(args, "default"), "default");
    BOOST_CHECK_EQUAL(settings::Foo::As<int64_t>::Get(args, 100), 100);
    BOOST_CHECK_EQUAL(settings::Foo::As<bool>::Get(args, true), true);
    BOOST_CHECK_EQUAL(settings::Foo::As<bool>::Get(args, false), false);
}

BOOST_AUTO_TEST_CASE(boolarg)
{
    ArgsManager local_args;

    const auto foo = std::make_pair("-foo", ArgsManager::ALLOW_ANY);
    SetupArgs(local_args, {foo});
    ResetArgs(local_args, "-foo");
    BOOST_CHECK(settings::Foo2::As<bool>::Get(local_args, false));
    BOOST_CHECK(settings::Foo2::As<bool>::Get(local_args, true));

    BOOST_CHECK(!settings::Fo::Get(local_args, false));
    BOOST_CHECK(settings::Fo::Get(local_args, true));

    BOOST_CHECK(!settings::FooO::Get(local_args, false));
    BOOST_CHECK(settings::FooO::Get(local_args, true));

    ResetArgs(local_args, "-foo=0");
    BOOST_CHECK(!settings::Foo2::As<bool>::Get(local_args, false));
    BOOST_CHECK(!settings::Foo2::As<bool>::Get(local_args, true));

    ResetArgs(local_args, "-foo=1");
    BOOST_CHECK(settings::Foo2::As<bool>::Get(local_args, false));
    BOOST_CHECK(settings::Foo2::As<bool>::Get(local_args, true));

    // New 0.6 feature: auto-map -nosomething to !-something:
    ResetArgs(local_args, "-nofoo");
    BOOST_CHECK(!settings::Foo2::As<bool>::Get(local_args, false));
    BOOST_CHECK(!settings::Foo2::As<bool>::Get(local_args, true));

    ResetArgs(local_args, "-nofoo=1");
    BOOST_CHECK(!settings::Foo2::As<bool>::Get(local_args, false));
    BOOST_CHECK(!settings::Foo2::As<bool>::Get(local_args, true));

    ResetArgs(local_args, "-foo -nofoo"); // -nofoo should win
    BOOST_CHECK(!settings::Foo2::As<bool>::Get(local_args, false));
    BOOST_CHECK(!settings::Foo2::As<bool>::Get(local_args, true));

    ResetArgs(local_args, "-foo=1 -nofoo=1"); // -nofoo should win
    BOOST_CHECK(!settings::Foo2::As<bool>::Get(local_args, false));
    BOOST_CHECK(!settings::Foo2::As<bool>::Get(local_args, true));

    ResetArgs(local_args, "-foo=0 -nofoo=0"); // -nofoo=0 should win
    BOOST_CHECK(settings::Foo2::As<bool>::Get(local_args, false));
    BOOST_CHECK(settings::Foo2::As<bool>::Get(local_args, true));

    // New 0.6 feature: treat -- same as -:
    ResetArgs(local_args, "--foo=1");
    BOOST_CHECK(settings::Foo2::As<bool>::Get(local_args, false));
    BOOST_CHECK(settings::Foo2::As<bool>::Get(local_args, true));

    ResetArgs(local_args, "--nofoo=1");
    BOOST_CHECK(!settings::Foo2::As<bool>::Get(local_args, false));
    BOOST_CHECK(!settings::Foo2::As<bool>::Get(local_args, true));
}

BOOST_AUTO_TEST_CASE(stringarg)
{
    ArgsManager local_args;

    const auto foo = std::make_pair("-foo", ArgsManager::ALLOW_ANY);
    const auto bar = std::make_pair("-bar", ArgsManager::ALLOW_ANY);
    SetupArgs(local_args, {foo, bar});
    ResetArgs(local_args, "");
    BOOST_CHECK_EQUAL(settings::Foo2::Get(local_args, ""), "");
    BOOST_CHECK_EQUAL(settings::Foo2::Get(local_args, "eleven"), "eleven");

    ResetArgs(local_args, "-foo -bar");
    BOOST_CHECK_EQUAL(settings::Foo2::Get(local_args, ""), "");
    BOOST_CHECK_EQUAL(settings::Foo2::Get(local_args, "eleven"), "");

    ResetArgs(local_args, "-foo=");
    BOOST_CHECK_EQUAL(settings::Foo2::Get(local_args, ""), "");
    BOOST_CHECK_EQUAL(settings::Foo2::Get(local_args, "eleven"), "");

    ResetArgs(local_args, "-foo=11");
    BOOST_CHECK_EQUAL(settings::Foo2::Get(local_args, ""), "11");
    BOOST_CHECK_EQUAL(settings::Foo2::Get(local_args, "eleven"), "11");

    ResetArgs(local_args, "-foo=eleven");
    BOOST_CHECK_EQUAL(settings::Foo2::Get(local_args, ""), "eleven");
    BOOST_CHECK_EQUAL(settings::Foo2::Get(local_args, "eleven"), "eleven");
}

BOOST_AUTO_TEST_CASE(intarg)
{
    ArgsManager local_args;

    const auto foo = std::make_pair("-foo", ArgsManager::ALLOW_ANY);
    const auto bar = std::make_pair("-bar", ArgsManager::ALLOW_ANY);
    SetupArgs(local_args, {foo, bar});

    ResetArgs(local_args, "");
    BOOST_CHECK(!settings::Foo2::As<std::optional<int64_t>>::Get(local_args).has_value());
    BOOST_CHECK(!settings::Bar::As<std::optional<uint8_t>>::Get(local_args).has_value());
    BOOST_CHECK_EQUAL(settings::Foo2::As<int64_t>::Get(local_args, 11), 11);
    BOOST_CHECK_EQUAL(settings::Foo2::As<int64_t>::Get(local_args, 0), 0);
    BOOST_CHECK_EQUAL(settings::Bar::As<std::optional<uint8_t>>::Get(local_args, uint8_t{222}), 222);
    BOOST_CHECK_EQUAL(settings::Bar::As<std::optional<uint8_t>>::Get(local_args, uint8_t{0}), 0);

    ResetArgs(local_args, "-foo -bar");
    BOOST_CHECK_EQUAL(settings::Foo2::As<std::optional<int64_t>>::Get(local_args), 0);
    BOOST_CHECK_EQUAL(settings::Bar::As<std::optional<uint8_t>>::Get(local_args), 0);
    BOOST_CHECK_EQUAL(settings::Foo2::As<int64_t>::Get(local_args, 11), 0);
    BOOST_CHECK_EQUAL(settings::Bar::As<std::optional<uint8_t>>::Get(local_args, uint8_t{222}), 0);

    // Check under-/overflow behavior.
    ResetArgs(local_args, "-foo=-9223372036854775809 -bar=9223372036854775808");
    BOOST_CHECK_EQUAL(settings::Foo2::As<std::optional<int64_t>>::Get(local_args), std::numeric_limits<int64_t>::min());
    BOOST_CHECK_EQUAL(settings::Bar::As<std::optional<uint8_t>>::Get(local_args), std::numeric_limits<uint8_t>::max());
    BOOST_CHECK_EQUAL(settings::Foo2::As<int64_t>::Get(local_args, 0), std::numeric_limits<int64_t>::min());
    BOOST_CHECK_EQUAL(settings::Bar::Get(local_args), std::numeric_limits<int64_t>::max());
    BOOST_CHECK_EQUAL(settings::Foo2::As<uint8_t>::Get(local_args, uint8_t{0}), std::numeric_limits<uint8_t>::min());
    BOOST_CHECK_EQUAL(settings::Bar::As<std::optional<uint8_t>>::Get(local_args, uint8_t{0}), std::numeric_limits<uint8_t>::max());

    ResetArgs(local_args, "-foo=11 -bar=12");
    BOOST_CHECK_EQUAL(settings::Foo2::As<std::optional<int64_t>>::Get(local_args), 11);
    BOOST_CHECK_EQUAL(settings::Bar::As<std::optional<uint8_t>>::Get(local_args), 12);
    BOOST_CHECK_EQUAL(settings::Foo2::As<int64_t>::Get(local_args, 0), 11);
    BOOST_CHECK_EQUAL(settings::Bar::As<std::optional<uint8_t>>::Get(local_args, uint8_t{11}), 12);

    ResetArgs(local_args, "-foo=NaN -bar=NotANumber");
    BOOST_CHECK_EQUAL(settings::Foo2::As<std::optional<int64_t>>::Get(local_args), 0);
    BOOST_CHECK_EQUAL(settings::Bar::As<std::optional<uint8_t>>::Get(local_args), 0);
    BOOST_CHECK_EQUAL(settings::Foo2::As<int64_t>::Get(local_args, 1), 0);
    BOOST_CHECK_EQUAL(settings::Bar::As<std::optional<uint8_t>>::Get(local_args, uint8_t{11}), 0);
}

BOOST_AUTO_TEST_CASE(patharg)
{
    ArgsManager local_args;

    const auto dir = std::make_pair("-dir", ArgsManager::ALLOW_ANY);
    SetupArgs(local_args, {dir});
    ResetArgs(local_args, "");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), fs::path{});

    const fs::path root_path{"/"};
    ResetArgs(local_args, "-dir=/");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), root_path);

    ResetArgs(local_args, "-dir=/.");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), root_path);

    ResetArgs(local_args, "-dir=/./");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), root_path);

    ResetArgs(local_args, "-dir=/.//");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), root_path);

#ifdef WIN32
    const fs::path win_root_path{"C:\\"};
    ResetArgs(local_args, "-dir=C:\\");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), win_root_path);

    ResetArgs(local_args, "-dir=C:/");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), win_root_path);

    ResetArgs(local_args, "-dir=C:\\\\");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), win_root_path);

    ResetArgs(local_args, "-dir=C:\\.");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), win_root_path);

    ResetArgs(local_args, "-dir=C:\\.\\");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), win_root_path);

    ResetArgs(local_args, "-dir=C:\\.\\\\");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), win_root_path);
#endif

    const fs::path absolute_path{"/home/user/.bitcoin"};
    ResetArgs(local_args, "-dir=/home/user/.bitcoin");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), absolute_path);

    ResetArgs(local_args, "-dir=/root/../home/user/.bitcoin");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), absolute_path);

    ResetArgs(local_args, "-dir=/home/./user/.bitcoin");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), absolute_path);

    ResetArgs(local_args, "-dir=/home/user/.bitcoin/");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), absolute_path);

    ResetArgs(local_args, "-dir=/home/user/.bitcoin//");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), absolute_path);

    ResetArgs(local_args, "-dir=/home/user/.bitcoin/.");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), absolute_path);

    ResetArgs(local_args, "-dir=/home/user/.bitcoin/./");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), absolute_path);

    ResetArgs(local_args, "-dir=/home/user/.bitcoin/.//");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), absolute_path);

    const fs::path relative_path{"user/.bitcoin"};
    ResetArgs(local_args, "-dir=user/.bitcoin");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), relative_path);

    ResetArgs(local_args, "-dir=somewhere/../user/.bitcoin");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), relative_path);

    ResetArgs(local_args, "-dir=user/./.bitcoin");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), relative_path);

    ResetArgs(local_args, "-dir=user/.bitcoin/");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), relative_path);

    ResetArgs(local_args, "-dir=user/.bitcoin//");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), relative_path);

    ResetArgs(local_args, "-dir=user/.bitcoin/.");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), relative_path);

    ResetArgs(local_args, "-dir=user/.bitcoin/./");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), relative_path);

    ResetArgs(local_args, "-dir=user/.bitcoin/.//");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, {}), relative_path);

    // Check negated and default argument handling. Specifying an empty argument
    // is the same as not specifying the argument. This is convenient for
    // scripting so later command line arguments can override earlier command
    // line arguments or bitcoin.conf values. Currently the -dir= case cannot be
    // distinguished from -dir case with no assignment, but #16545 would add the
    // ability to distinguish these in the future (and treat the no-assign case
    // like an imperative command or an error).
    ResetArgs(local_args, "");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, "default"), fs::path{"default"});
    ResetArgs(local_args, "-dir=override");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, "default"), fs::path{"override"});
    ResetArgs(local_args, "-dir=");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, "default"), fs::path{"default"});
    ResetArgs(local_args, "-dir");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, "default"), fs::path{"default"});
    ResetArgs(local_args, "-nodir");
    BOOST_CHECK_EQUAL(settings::Dir::Get(local_args, "default"), fs::path{""});
}

BOOST_AUTO_TEST_CASE(doubledash)
{
    ArgsManager local_args;

    const auto foo = std::make_pair("-foo", ArgsManager::ALLOW_ANY);
    const auto bar = std::make_pair("-bar", ArgsManager::ALLOW_ANY);
    SetupArgs(local_args, {foo, bar});
    ResetArgs(local_args, "--foo");
    BOOST_CHECK_EQUAL(settings::Foo2::As<bool>::Get(local_args, false), true);

    ResetArgs(local_args, "--foo=verbose --bar=1");
    BOOST_CHECK_EQUAL(settings::Foo2::Get(local_args, ""), "verbose");
    BOOST_CHECK_EQUAL(settings::Bar::Get(local_args), 1);
}

BOOST_AUTO_TEST_CASE(boolargno)
{
    ArgsManager local_args;

    const auto foo = std::make_pair("-foo", ArgsManager::ALLOW_ANY);
    const auto bar = std::make_pair("-bar", ArgsManager::ALLOW_ANY);
    SetupArgs(local_args, {foo, bar});
    ResetArgs(local_args, "-nofoo");
    BOOST_CHECK(!settings::Foo2::As<bool>::Get(local_args, true));
    BOOST_CHECK(!settings::Foo2::As<bool>::Get(local_args, false));

    ResetArgs(local_args, "-nofoo=1");
    BOOST_CHECK(!settings::Foo2::As<bool>::Get(local_args, true));
    BOOST_CHECK(!settings::Foo2::As<bool>::Get(local_args, false));

    ResetArgs(local_args, "-nofoo=0");
    BOOST_CHECK(settings::Foo2::As<bool>::Get(local_args, true));
    BOOST_CHECK(settings::Foo2::As<bool>::Get(local_args, false));

    ResetArgs(local_args, "-foo --nofoo"); // --nofoo should win
    BOOST_CHECK(!settings::Foo2::As<bool>::Get(local_args, true));
    BOOST_CHECK(!settings::Foo2::As<bool>::Get(local_args, false));

    ResetArgs(local_args, "-nofoo -foo"); // foo always wins:
    BOOST_CHECK(settings::Foo2::As<bool>::Get(local_args, true));
    BOOST_CHECK(settings::Foo2::As<bool>::Get(local_args, false));
}

BOOST_AUTO_TEST_CASE(logargs)
{
    ArgsManager local_args;

    const auto okaylog_bool = std::make_pair("-okaylog-bool", ArgsManager::ALLOW_ANY);
    const auto okaylog_negbool = std::make_pair("-okaylog-negbool", ArgsManager::ALLOW_ANY);
    const auto okaylog = std::make_pair("-okaylog", ArgsManager::ALLOW_ANY);
    const auto dontlog = std::make_pair("-dontlog", ArgsManager::ALLOW_ANY | ArgsManager::SENSITIVE);
    SetupArgs(local_args, {okaylog_bool, okaylog_negbool, okaylog, dontlog});
    ResetArgs(local_args, "-okaylog-bool -nookaylog-negbool -okaylog=public -dontlog=private42");

    // Everything logged to debug.log will also append to str
    std::string str;
    auto print_connection = LogInstance().PushBackCallback(
        [&str](const std::string& s) {
            str += s;
        });

    // Log the arguments
    local_args.LogArgs();

    LogInstance().DeleteCallback(print_connection);
    // Check that what should appear does, and what shouldn't doesn't.
    BOOST_CHECK(str.find("Command-line arg: okaylog-bool=\"\"") != std::string::npos);
    BOOST_CHECK(str.find("Command-line arg: okaylog-negbool=false") != std::string::npos);
    BOOST_CHECK(str.find("Command-line arg: okaylog=\"public\"") != std::string::npos);
    BOOST_CHECK(str.find("dontlog=****") != std::string::npos);
    BOOST_CHECK(str.find("private42") == std::string::npos);
}

BOOST_AUTO_TEST_SUITE_END()
