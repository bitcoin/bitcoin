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

//! Traits of a setting type, saying how stored JSON values are converted to
//! the type.
//!
//! - Get(): converts stored JSON to the type, or returns false if the JSON
//!   value is not one that the type accepts.
//!
//! The legacy parameter is true for legacy settings (SettingOptions::legacy),
//! and what is done for legacy settings is in a block marked "Legacy:".
//! Only legacy settings are supported so far. Checked settings are
//! implemented in #16545.
template <typename T, bool legacy>
struct SettingTraits;

template <bool legacy>
struct SettingTraits<bool, legacy> {
    static bool Get(const SettingsValue& setting, bool& out)
    {
        if constexpr (legacy) {
            // Legacy: any value is converted to a bool. Strings are
            // interpreted as integers, and are true if nonzero or empty.
            if (auto value{SettingToBool(setting)}) out = *value;
            return !setting.isNull();
        }
    }
};

template <typename T, bool legacy>
    requires(std::is_integral_v<T> && !std::is_same_v<T, bool>)
struct SettingTraits<T, legacy> {
    static bool Get(const SettingsValue& setting, T& out)
    {
        if constexpr (legacy) {
            // Legacy: any value is converted to an integer. Strings that
            // are not numbers are 0, numbers followed by other characters
            // are accepted, and out of range values are clamped.
            if (auto value{SettingTo<T>(setting)}) out = *value;
            return !setting.isNull();
        }
    }
};

template <bool legacy>
struct SettingTraits<std::string, legacy> {
    static bool Get(const SettingsValue& setting, std::string& out)
    {
        if constexpr (legacy) {
            // Legacy: any value is converted to a string. A disabled setting
            // is "0", not an empty string, and numbers and true are
            // converted too.
            if (auto value{SettingToString(setting)}) out = *value;
            return !setting.isNull();
        }
    }
};

template <bool legacy>
struct SettingTraits<fs::path, legacy> {
    static bool Get(const SettingsValue& setting, fs::path& out)
    {
        if constexpr (legacy) {
            // Legacy: numbers and true are converted to paths too.
            if (auto value{SettingToPath(setting)}) out = *value;
            return !setting.isNull();
        }
    }
};

//! State of a setting that was not specified.
template <bool legacy>
struct SettingTraits<Unset, legacy> {
    static bool Get(const SettingsValue& setting, Unset&) { return setting.isNull(); }
};

//! State of a setting that is enabled without a value.
template <bool legacy>
struct SettingTraits<Enabled, legacy> {
    static bool Get(const SettingsValue& setting, Enabled&) { return setting.isTrue(); }
};

//! State of a setting that is disabled.
template <bool legacy>
struct SettingTraits<Disabled, legacy> {
    static bool Get(const SettingsValue& setting, Disabled&) { return setting.isFalse(); }
};

//! Type for retrieving the stored JSON value of a setting unchanged.
template <bool legacy>
struct SettingTraits<SettingsValue, legacy> {
    static bool Get(const SettingsValue& setting, SettingsValue& out)
    {
        out = setting;
        return true;
    }
};

//! std::optional is nullopt if the setting was not specified.
template <typename T, bool legacy>
struct SettingTraits<std::optional<T>, legacy> {
    static bool Get(const SettingsValue& setting, std::optional<T>& out)
    {
        T value{};
        if (!SettingTraits<T, legacy>::Get(setting, value)) return false;
        out = std::move(value);
        return true;
    }
};

//! std::vector is a list setting, which can be specified more than once.
template <typename T, bool legacy>
struct SettingTraits<std::vector<T>, legacy> {
    static constexpr bool is_list{true};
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

template <typename T, SettingOptions options>
void SettingRegister(ArgsManager& manager, const std::string& summary, const std::string& help, OptionsCategory category)
{
    manager.AddArg(summary, help, SettingFlags(options), category);
}

//! Retrieve value of a setting of type T.
template <typename T, SettingOptions options, typename DefaultFn>
T SettingGet(const ArgsManager& manager, std::string_view summary, DefaultFn default_fn)
{
    // Raw JSON values are retrieved the same way for all settings.
    constexpr bool legacy{options.legacy || std::is_same_v<T, SettingsValue>};
    static_assert(legacy, "Settings without the legacy option are not supported yet.");
    using Traits = SettingTraits<T, legacy>;
    const std::string name{SettingName(summary)};
    // Value to return if the setting was not specified.
    auto unset_value{[&]() -> T {
        if constexpr (!std::is_same_v<DefaultFn, std::nullptr_t>) {
            return default_fn();
        } else if constexpr (legacy) {
            return T{};
        }
    }};
    if constexpr (ListSetting<T>) {
        // Values are added to the default value, and values that can't be
        // converted are skipped.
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
    }
}
} // namespace internal
} // namespace common

#endif // BITCOIN_COMMON_SETTING_INTERNAL_H
