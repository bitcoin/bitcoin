// Copyright (c) 2024 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_COMMON_SETTING_H
#define BITCOIN_COMMON_SETTING_H

#include <common/args.h>

#include <univalue.h>

#include <algorithm>
#include <string>

namespace common {
//! State representing a setting that is unset
struct Unset {};
//! Type for declaring a setting that a program registers, so it is accepted,
//! and does not retrieve through the declaration. Examples are settings of
//! another program that are accepted and ignored. An unused setting has to
//! be a legacy setting, and it can't be retrieved with Setting::Get().
struct Unused {};
//! State representing a setting that is enabled without a value ("-setting")
struct Enabled {};
//! State representing a setting that is disabled ("-nosetting")
struct Disabled {};

//! Compile-time options controlling setting parsing behavior that can be passed
//! as a Setting<> struct template parameter below.
struct SettingOptions {
    //! Enable backwards compatible parsing and type-coercion behaviors. A
    //! legacy setting accepts any value, like a setting registered with
    //! ArgsManager::AddArg, and its value is coerced to the setting type when
    //! it is retrieved, so for example -foo=abc is 0 for an integer setting.
    //!
    //! Without this option the setting is a checked setting: its values are
    //! checked against the setting type when the command line and
    //! configuration files are parsed, and invalid values are errors. See
    //! the Setting documentation below for the syntax each type accepts.
    //!
    //! The option exists because checking values changes which values a
    //! setting accepts, so existing settings keep their behavior unless the
    //! option is removed from their declarations. New settings should not
    //! use it.
    bool legacy{false};
    //! Enable ArgsManager::DEBUG_ONLY flag.
    bool debug_only{false};
    //! Enable ArgsManager::NETWORK_ONLY flag.
    bool network_only{false};
    //! Enable ArgsManager::SENSITIVE flag.
    bool sensitive{false};
    //! Whether the setting can be disabled (-nofoo). False enables the
    //! ArgsManager::DISALLOW_NEGATION flag.
    bool allow_disabled{true};
    //! Whether the setting can be enabled without a value (-foo). False
    //! enables the ArgsManager::DISALLOW_ELISION flag.
    bool allow_enabled{true};
};

//! Enables passing string literals as single template arguments to other templates, nullable
template <size_t N, typename T = char[N]>
struct StringLiteral {
    constexpr StringLiteral(const char (&str)[N])
    {
        std::copy_n(str, N, value);
    }
    constexpr StringLiteral(std::nullptr_t)
    {
    }
    T value{};
};

StringLiteral(std::nullptr_t) -> StringLiteral<1, std::nullptr_t>;
} // namespace common

#include <common/setting_internal.h>

namespace common {
//! Setting template struct used to declare name, type, and behavior of command
//! line and configuration settings.
//!
//! The template takes 4 parameters meant to be specified by users, followed by
//! additional parameters that are used internally.
//!
//! @tparam summary string like "-fastprune" or "-blocksdir=<dir>" with the
//!     name of the setting and optional argument information
//!
//! @tparam T type of the setting. Accepts simple types like bool, int, and
//!     std::string, or composite types like std::optional<std::string> or
//!     std::vector<int>. The type common::Unused
//!     is for settings that are registered and not retrieved through the
//!     declaration.
//!
//!     For checked settings (settings without the legacy option), the type
//!     determines which syntax is accepted on the command line and in
//!     configuration files, and what Get() returns:
//!
//!     | Syntax     | bool  | integer | std::string, fs::path |
//!     | ---------- | :---: | :-----: | :-------------------: |
//!     | -foo       | true  | error   | error                 |
//!     | -foo=1     | true  | 1       | "1"                   |
//!     | -foo=0     | false | 0       | "0"                   |
//!     | -foo=123   | error | 123     | "123"                 |
//!     | -foo=abc   | error | error   | "abc"                 |
//!     | -nofoo     | false | 0       | ""                    |
//!     | -nofoo=1   | false | 0       | ""                    |
//!     | -nofoo=abc | error | error   | error                 |
//!     | -foo=      | unset | unset   | unset                 |
//!
//!     Integer values have to be in the range of the integer type. A setting
//!     that is unset, because it was not specified or was specified with an
//!     empty value, is retrieved as its default value if it was declared
//!     with one, and otherwise as false, 0, or an empty string or path.
//!     An empty value overrides values specified earlier on the command line
//!     and values from configuration files, so it can be used to go back to
//!     the default.
//!
//!     Values that are not parsed from the command line or a configuration
//!     file, like values in the settings.json file and values set by code,
//!     have to be JSON values the type accepts: booleans, numbers and
//!     strings as shown above, or null for an unset setting. A string is
//!     also accepted by bool and integer settings if it would be valid on
//!     the command line. Values in settings.json are checked when the file
//!     is read, and other invalid values are errors when the setting is
//!     retrieved.
//!
//!     A checked setting can only be assigned once in a section of a
//!     configuration file.
//!
//!     std::optional<T> accepts the same syntax as T, and is retrieved as
//!     nullopt when the setting is unset. Use it when there is no simple
//!     default value, or when an unset setting needs to be distinguished
//!     from one that was specified. Checked list settings (std::vector) are
//!     not supported yet.
//!
//!     Whether a setting can be disabled is also determined by the type, and
//!     disabling can be disallowed with SettingOptions::allow_disabled.
//!
//! @tparam options SettingOptions instance specifying additional options to
//!        apply to this setting.
//!
//! @tparam help_str optional help string describing purpose and behavior of the
//!     setting. It can be a formatted string accepting printf-style % arguments,
//!     which can be formatted at runtime using HelpFn/HelpArgs or
//!     DefaultFn/DefaultArgs features (described below).
template <StringLiteral summary, typename T, SettingOptions options = SettingOptions{}, StringLiteral help_str = nullptr, auto help_fn = nullptr, auto default_fn = nullptr, OptionsCategory category = OptionsCategory::OPTIONS>
struct Setting {
    using value_t = internal::RemoveOptional<T>::type;

    //! Return help string describing setting.
    static std::string Help(const auto&... args)
    {
        return internal::SettingHelp<T, help_str>(help_fn, default_fn, args...);
    }

    //! Register setting with ArgsManager.
    static void Register(ArgsManager& manager, const auto&... args)
    {
        internal::SettingRegister<T, options>(manager, summary.value, Help(args...), category);
    }

    //! Retrieve setting value from ArgsManager.
    static T Get(const ArgsManager& manager)
    {
        return internal::SettingGet<T, options>(manager, summary.value, default_fn);
    }

    //! Retrieve setting value from ArgsManager, or the specified default value
    //! if the setting is unset.
    static value_t Get(const ArgsManager& manager, const value_t& default_value)
    {
        return internal::SettingGet<value_t, options>(manager, summary.value, [&] { return default_value; });
    }

    //! Retrieve dynamically-typed settings value from ArgsManager. Can be used
    //! to access raw settings values for special cases, but this is primarily
    //! used by legacy code that preceded support for std::optional,
    //! common::Unset, and common::Disabled types and is used to check for
    //! values in disabled and unset states. New code should generally prefer to
    //! call Get() on a setting declared with a type that can represent these
    //! states, such as std::optional.
    static SettingsValue Value(const ArgsManager& manager)
    {
        return internal::SettingGet<SettingsValue, options>(manager, summary.value, nullptr);
    }

    //! HelpFn accessor specifying a lambda or callback function that can format the
    //! help string. The function should take the format string as an argument,
    //! plus any optional register_options passed to the Register method, and
    //! return a formatted std::string.
    template <auto _help_fn>
    using HelpFn = Setting<summary, T, options, help_str, _help_fn, default_fn, category>;

    //! HelpArgs accessor which is a simpler alternative to HelpFn and can be
    //! used with the format string does not require any runtime values. It
    //! accept a list of constexpr values, and calls tinyformat to format the
    //! help string with those values.
    template <auto... args>
    using HelpArgs = HelpFn<internal::HelpFormat<args...>{}>;

    //! Default accessor which sets a default value for the Setting. The
    //! specified value will be returned by Setting::Get calls if the setting
    //! was not specified in the command line, config file, or settings.json
    //! file. The specified value will also be substituted in the help string if
    //! HelpArgs or HelpFn are not specified.
    template <auto _default>
    using Default = Setting<summary, T, options, help_str, help_fn, internal::Constant<_default>{}, category>;

    //! DefaultFn accessor which sets a default value for the Setting. This
    //! provides the same functionality as the Default<> accessor described
    //! above, except it accepts a lambda expression instead of a constexpr
    //! value so the value does not have to be known at compile time.
    template <auto _default_fn>
    using DefaultFn = Setting<summary, T, options, help_str, help_fn, _default_fn, category>;

    //! Category accessor overriding default setting OptionsCategory.
    template <OptionsCategory _category>
    using Category = Setting<summary, T, options, help_str, help_fn, default_fn, _category>;

    //! Hidden accessor for registering the setting as a hidden setting, in
    //! OptionsCategory::HIDDEN and without help text. Hidden settings are
    //! not listed in help output, so the help text is dropped, as it is for
    //! settings registered with ArgsManager::AddHiddenArgs. This also means
    //! a program can register another program's setting as hidden without
    //! needing the functions and variables its help text is formatted with.
    using Hidden = Setting<summary, T, options, nullptr, nullptr, default_fn, OptionsCategory::HIDDEN>;

    //! As accessor for retrieving the setting as a different type than the one
    //! it was declared with. It only exists to support legacy code that
    //! retrieves the same setting as different types in different places, and
    //! makes those places easy to find. The accessed setting has the same
    //! name and options as the declared one, so the two can't get out of
    //! sync, but it does not inherit the default value, which has the
    //! declared type. New code should use the declared type.
    //!
    //! It is a compile error to retrieve a checked setting with this accessor,
    //! because the values of a checked setting are only valid for the
    //! declared type.
    template <typename U>
    using As = Setting<summary, std::conditional_t<options.legacy, U, internal::AsAccessorRequiresLegacySetting>, options, help_str, help_fn, nullptr, category>;
};
} // namespace common

#endif // BITCOIN_COMMON_SETTING_H
