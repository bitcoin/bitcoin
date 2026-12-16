// Copyright (c) 2024 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_COMMON_SETTING_INTERNAL_H
#define BITCOIN_COMMON_SETTING_INTERNAL_H

#include <common/args.h>
#include <common/settings.h>
#include <tinyformat.h>
#include <univalue.h>
#include <util/fs.h>
#include <util/strencodings.h>
#include <util/string.h>

#include <algorithm>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace common {
namespace internal {
template <typename T>
struct RemoveOptional {
    using type = T;
};
template <typename U>
struct RemoveOptional<std::optional<U>> {
    using type = U;
};

//! Type the As accessor of a checked setting uses in place of the requested
//! type. It is not a setting type, so trying to retrieve the setting does not
//! compile, with an error naming this struct.
struct AsAccessorRequiresLegacySetting;

inline std::string_view SettingName(std::string_view summary)
{
    return summary.substr(0, summary.find_first_of('='));
}

consteval int SettingFlags(SettingOptions options)
{
    int flags = 0;
    if (options.debug_only) flags |= ArgsManager::DEBUG_ONLY;
    if (options.network_only) flags |= ArgsManager::NETWORK_ONLY;
    if (options.sensitive) flags |= ArgsManager::SENSITIVE;
    if (!options.allow_disabled) flags |= ArgsManager::DISALLOW_NEGATION;
    if (!options.allow_enabled) flags |= ArgsManager::DISALLOW_ELISION;
    return flags;
}

template <typename T, typename DefaultFn>
T ConstructDefault(DefaultFn default_fn)
{
    if constexpr (std::is_same_v<DefaultFn, std::nullptr_t>) {
        return T{};
    } else {
        return default_fn();
    }
}

template <auto _value>
struct Constant {
    static constexpr auto value = _value;
    using type = decltype(value);
    constexpr auto operator()() const { return value; }
};

template <typename T, auto help_str, typename DefaultFn>
struct HelpArg {
    DefaultFn default_fn;

    HelpArg(DefaultFn default_fn) : default_fn{std::move(default_fn)} {}
    T DefaultValue() const { return ConstructDefault<T>(default_fn); }
    std::string Format(const auto&... args) const
    {
        constexpr util::ConstevalFormatString<sizeof...(args)> fmt{help_str.value};
        return strprintf(fmt, args...);
    }
};

template <auto... args>
struct HelpFormat {
    auto operator()(const auto& help) const { return help.Format(args...); };
};

template <typename T, auto help_str, typename HelpFn, typename DefaultFn>
std::string SettingHelp(HelpFn help_fn, DefaultFn default_fn, const auto&... args)
{
    std::string ret;
    if constexpr (std::is_same_v<decltype(help_str.value), std::nullptr_t>) {
        // No help string, so there is nothing to format, even if the setting
        // has a default value.
    } else if constexpr (!std::is_same_v<HelpFn, std::nullptr_t>) {
        ret = help_fn(HelpArg<T, help_str, DefaultFn>{default_fn}, args...);
    } else if constexpr (!std::is_same_v<DefaultFn, std::nullptr_t>) {
        ret = strprintf(util::ConstevalFormatString<1>{help_str.value}, default_fn());
    } else if constexpr (!std::is_same_v<decltype(help_str.value), std::nullptr_t>) {
        ret = help_str.value;
    }
    return ret;
}

//! Traits of a setting type, saying which syntax the type accepts on the
//! command line and in configuration files, and how stored JSON values are
//! converted to the type.
//!
//! - accept_disabled: whether the setting can be disabled (-nofoo). Disabled
//!   settings are stored as JSON false.
//! - accept_enabled: whether the setting can be enabled without a value (-foo).
//!   Settings enabled without a value are stored as JSON true.
//! - accept_unset: whether a default-constructed value of the type represents a
//!   setting that was not specified. If not, the setting needs to be declared
//!   with a default value.
//! - expected: description of valid values, for error messages.
//! - Parse(): converts a value specified with -foo=value to JSON, or returns
//!   nullopt if it is not valid for the type.
//! - Get(): converts stored JSON to the type, or returns false if the JSON
//!   value is not one that the type accepts.
//!
//! The legacy parameter is true for legacy settings (SettingOptions::legacy).
//! Legacy settings accept any syntax and store values as strings, so only
//! Get() is used for them, and everything legacy settings do differently
//! there is in a block marked "Legacy:".
template <typename T, bool legacy>
struct SettingTraits;

template <typename T>
std::string SettingExpected();

template <bool legacy>
struct SettingTraits<bool, legacy> {
    static constexpr bool accept_disabled{true};
    static constexpr bool accept_enabled{true};
    static constexpr bool accept_unset{true};
    static constexpr const char* expected{"set to 0 or 1"};
    static std::optional<SettingsValue> Parse(std::string_view value)
    {
        if (value == "0") return false;
        if (value == "1") return true;
        return std::nullopt;
    }
    static bool Get(const SettingsValue& setting, bool& out)
    {
        if constexpr (legacy) {
            // Legacy: any value is converted to a bool. Strings are
            // interpreted as integers, and are true if nonzero or empty.
            if (auto value{SettingToBool(setting)}) out = *value;
            return !setting.isNull();
        }
        // Stored strings are parsed like command line values. They can come
        // from the settings.json file, or from code setting values of
        // settings that are not registered.
        if (setting.isStr()) {
            const auto parsed{Parse(setting.get_str())};
            if (parsed) out = parsed->get_bool();
            return parsed.has_value();
        }
        if (!setting.isBool()) return false;
        out = setting.get_bool();
        return true;
    }
};

template <typename T, bool legacy>
    requires(std::is_integral_v<T> && !std::is_same_v<T, bool>)
struct SettingTraits<T, legacy> {
    static constexpr bool accept_disabled{true};
    static constexpr bool accept_enabled{false};
    static constexpr bool accept_unset{true};
    static constexpr const char* expected{"set to an integer"};
    static std::optional<SettingsValue> Parse(std::string_view value)
    {
        // Parsing as T rejects values that are out of range for the type.
        if (const auto parsed{ToIntegral<T>(value)}) return SettingsValue{*parsed};
        return std::nullopt;
    }
    static bool Get(const SettingsValue& setting, T& out)
    {
        if constexpr (legacy) {
            // Legacy: any value is converted to an integer. Strings that
            // are not numbers are 0, numbers followed by other characters
            // are accepted, and out of range values are clamped.
            if (auto value{SettingTo<T>(setting)}) out = *value;
            return !setting.isNull();
        }
        if (setting.isFalse()) {
            out = 0;
            return true;
        }
        // Stored strings are parsed like command line values. Stored numbers
        // can come from the settings.json file, so they are not known to be
        // integers in range either.
        if (!setting.isNum() && !setting.isStr()) return false;
        const auto parsed{ToIntegral<T>(setting.getValStr())};
        if (parsed) out = *parsed;
        return parsed.has_value();
    }
};

template <bool legacy>
struct SettingTraits<std::string, legacy> {
    static constexpr bool accept_disabled{true};
    static constexpr bool accept_enabled{false};
    static constexpr bool accept_unset{true};
    static constexpr const char* expected{"set to a string"};
    static std::optional<SettingsValue> Parse(std::string_view value) { return std::string{value}; }
    static bool Get(const SettingsValue& setting, std::string& out)
    {
        if constexpr (legacy) {
            // Legacy: any value is converted to a string. A disabled setting
            // is "0", not an empty string, and numbers and true are
            // converted too.
            if (auto value{SettingToString(setting)}) out = *value;
            return !setting.isNull();
        }
        if (setting.isFalse()) {
            out.clear();
            return true;
        }
        if (!setting.isStr()) return false;
        out = setting.get_str();
        return true;
    }
};

template <bool legacy>
struct SettingTraits<fs::path, legacy> {
    static constexpr bool accept_disabled{true};
    static constexpr bool accept_enabled{false};
    static constexpr bool accept_unset{true};
    static constexpr const char* expected{"set to a path"};
    static std::optional<SettingsValue> Parse(std::string_view value) { return std::string{value}; }
    static bool Get(const SettingsValue& setting, fs::path& out)
    {
        if constexpr (legacy) {
            // Legacy: numbers and true are converted to paths too.
            if (auto value{SettingToPath(setting)}) out = *value;
            return !setting.isNull();
        }
        if (!setting.isFalse() && !setting.isStr()) return false;
        // Paths are normalized the same way for legacy settings.
        out = SettingToPath(setting).value_or(fs::path{});
        return true;
    }
};

//! Type for a setting which does not accept any value.
template <bool legacy>
struct SettingTraits<Unset, legacy> {
    static constexpr bool accept_disabled{false};
    static constexpr bool accept_enabled{false};
    static constexpr bool accept_unset{true};
    static constexpr const char* expected{"left unset"};
    static std::optional<SettingsValue> Parse(std::string_view) { return std::nullopt; }
    static bool Get(const SettingsValue& setting, Unset&) { return setting.isNull(); }
};

//! Type for a setting which can only be enabled without a value (-foo).
template <bool legacy>
struct SettingTraits<Enabled, legacy> {
    static constexpr bool accept_disabled{false};
    static constexpr bool accept_enabled{true};
    static constexpr bool accept_unset{false};
    static constexpr const char* expected{"specified without a value"};
    static std::optional<SettingsValue> Parse(std::string_view) { return std::nullopt; }
    static bool Get(const SettingsValue& setting, Enabled&) { return setting.isTrue(); }
};

//! Type for a setting which can only be disabled (-nofoo).
template <bool legacy>
struct SettingTraits<Disabled, legacy> {
    static constexpr bool accept_disabled{true};
    static constexpr bool accept_enabled{false};
    static constexpr bool accept_unset{false};
    static constexpr const char* expected{"negated"};
    static std::optional<SettingsValue> Parse(std::string_view) { return std::nullopt; }
    static bool Get(const SettingsValue& setting, Disabled&) { return setting.isFalse(); }
};

//! Type for retrieving the stored JSON value of a setting unchanged.
template <bool legacy>
struct SettingTraits<SettingsValue, legacy> {
    static constexpr const char* expected{"set to any value"};
    static bool Get(const SettingsValue& setting, SettingsValue& out)
    {
        out = setting;
        return true;
    }
};

//! std::optional accepts the same syntax as the type it wraps, and is nullopt
//! if the setting was not specified.
template <typename T, bool legacy>
struct SettingTraits<std::optional<T>, legacy> {
    static constexpr bool accept_disabled{SettingTraits<T, legacy>::accept_disabled};
    static constexpr bool accept_enabled{SettingTraits<T, legacy>::accept_enabled};
    static constexpr bool accept_unset{true};
    static std::string Expected() { return SettingExpected<T>(); }
    static std::optional<SettingsValue> Parse(std::string_view value) { return SettingTraits<T, legacy>::Parse(value); }
    static bool Get(const SettingsValue& setting, std::optional<T>& out)
    {
        T value{};
        if (!SettingTraits<T, legacy>::Get(setting, value)) return false;
        out = std::move(value);
        return true;
    }
};

//! Description of the values a setting type accepts, for error messages.
template <typename T>
std::string SettingExpected()
{
    if constexpr (requires { SettingTraits<T, false>::Expected(); }) {
        return SettingTraits<T, false>::Expected();
    } else {
        return SettingTraits<T, false>::expected;
    }
}

//! Value of a setting type representing a setting that was not specified.
//! Only available if SettingTraits<T>::accept_unset is true.
template <typename T>
T SettingUnset()
{
    return T{};
}

//! std::vector is a list setting, which can be specified more than once.
//! Lists are only supported for legacy settings so far, so there is no
//! Parse() function.
template <typename T, bool legacy>
struct SettingTraits<std::vector<T>, legacy> {
    static constexpr bool is_list{true};
    static constexpr const char* expected{"a list"};
    //! Add one stored value to the list.
    static bool Append(const SettingsValue& setting, std::vector<T>& out)
    {
        if constexpr (std::is_same_v<T, std::string>) {
            // Legacy: elements of string lists are converted the way
            // ArgsManager::GetArgs() does, which unlike the conversion of
            // single strings throws if an element is null or a number.
            // Those can only come from a settings.json file.
            out.emplace_back(setting.isFalse() ? "0" : setting.isTrue() ? "1" : setting.get_str());
            return true;
        }
        T value{};
        if (!SettingTraits<T, legacy>::Get(setting, value)) return false;
        out.push_back(std::move(value));
        return true;
    }
};

//! An optional list is nullopt if the setting was not specified.
template <typename T, bool legacy>
struct SettingTraits<std::optional<std::vector<T>>, legacy> {
    static constexpr bool is_list{true};
    static constexpr const char* expected{"a list"};
    static bool Append(const SettingsValue& setting, std::optional<std::vector<T>>& out)
    {
        const bool empty{!out};
        if (empty) out.emplace();
        const bool appended{SettingTraits<std::vector<T>, legacy>::Append(setting, *out)};
        if (empty && !appended) out.reset();
        return appended;
    }
};

//! Whether a setting type is a list.
template <typename T>
concept ListSetting = requires { SettingTraits<T, true>::is_list; };

//! Type of one value of a setting: the element type of a list, and the
//! wrapped type of an optional.
template <typename T>
struct ValueType {
    using type = T;
};
template <typename T>
struct ValueType<std::optional<T>> : ValueType<T> {
};
template <typename T>
struct ValueType<std::vector<T>> : ValueType<T> {
};

//! Parse a value specified for a setting of type T.
template <typename T>
std::optional<SettingsValue> SettingParseValue(std::string_view value, std::string& error)
{
    return SettingTraits<T, false>::Parse(value);
}

//! Check a stored JSON value of a setting of type T that was not parsed from
//! a string, like a value from the settings.json file. For a list setting
//! the value is one element.
template <typename T>
bool SettingCheckStored(const SettingsValue& value, std::string& expected)
{
    if (value.isNull()) return true;
    using V = typename ValueType<T>::type;
    V converted{};
    if (!SettingTraits<V, false>::Get(value, converted)) {
        expected = strprintf("It must be %s.", SettingExpected<T>());
        return false;
    }
    return true;
}

//! Information ArgsManager needs about a setting of type T, including the
//! syntax it accepts, for ParseSettingValue().
template <typename T, SettingOptions options>
ArgInfo SettingArgInfo()
{
    ArgInfo info{.legacy = options.legacy, .allow_disabled = options.allow_disabled, .allow_enabled = options.allow_enabled};
    if constexpr (!options.legacy) {
        using Traits = SettingTraits<T, false>;
        info.allow_disabled = info.allow_disabled && Traits::accept_disabled;
        info.allow_enabled = info.allow_enabled && Traits::accept_enabled;
        info.parse = &SettingParseValue<T>;
        info.expected = &SettingExpected<T>;
        info.check_stored = &SettingCheckStored<T>;
    }
    return info;
}

template <typename T, SettingOptions options>
void SettingRegister(ArgsManager& manager, const std::string& summary, const std::string& help, OptionsCategory category)
{
    manager.AddArg(summary, help, SettingFlags(options), category, SettingArgInfo<T, options>());
}

//! Retrieve value of a setting of type T.
template <typename T, SettingOptions options, typename DefaultFn>
T SettingGet(const ArgsManager& manager, std::string_view summary, DefaultFn default_fn)
{
    // Raw JSON values are retrieved the same way for all settings.
    constexpr bool legacy{options.legacy || std::is_same_v<T, SettingsValue>};
    using Traits = SettingTraits<T, legacy>;
    const std::string name{SettingName(summary)};
    // Value to return if the setting was not specified, or was unset with
    // -foo=.
    auto unset_value{[&]() -> T {
        if constexpr (!std::is_same_v<DefaultFn, std::nullptr_t>) {
            return default_fn();
        } else if constexpr (legacy) {
            return T{};
        } else {
            static_assert(Traits::accept_unset, "Setting type has no value representing an unset setting, so the setting needs a default value, or a type like std::optional which has one.");
            return SettingUnset<T>();
        }
    }};
    // Values from the command line and configuration files were checked when
    // they were parsed, so this error can only happen for values that were
    // not parsed, like values in the settings.json file.
    auto invalid{[&](const SettingsValue& setting) {
        return std::runtime_error(strprintf("Invalid value %s for setting %s. It must be %s.", setting.write(), name, SettingExpected<T>()));
    }};
    if constexpr (ListSetting<T>) {
        // Legacy: values are added to the default value, and values that
        // can't be converted are skipped. Lists are only supported for
        // legacy settings so far.
        T ret{unset_value()};
        for (const SettingsValue& setting : manager.GetSettingsList(name)) Traits::Append(setting, ret);
        return ret;
    } else {
        const SettingsValue setting{manager.GetSetting(name)};
        if constexpr (legacy) {
            // Legacy: a value that can't be converted is ignored and the
            // default value is returned, and types like Unset are converted
            // from a null value.
            T ret{unset_value()};
            Traits::Get(setting, ret);
            return ret;
        }
        if (setting.isNull()) return unset_value();
        T ret{};
        if (!Traits::Get(setting, ret)) throw invalid(setting);
        return ret;
    }
}
} // namespace internal
} // namespace common

#endif // BITCOIN_COMMON_SETTING_INTERNAL_H
