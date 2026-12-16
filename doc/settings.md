# Settings

This is an introduction for developers to declaring and using command line and
configuration file settings with the `common::Setting` class. The reference
documentation, with the details this guide leaves out, is in
[`src/common/setting.h`](../src/common/setting.h). Documentation for users of
settings is in [bitcoin-conf.md](bitcoin-conf.md).

## Status

New settings should be [checked settings](#checked-settings), whose values
are validated when they are parsed. Settings that existed before the
`Setting` class are [legacy settings](#legacy-settings), declared with
`SettingOptions{.legacy = true}`, and behave as they did. Not every setting is declared with
the class yet, and [#31260](https://github.com/bitcoin/bitcoin/pull/31260) declares the rest. Checked list settings are
implemented in [#17580](https://github.com/bitcoin/bitcoin/pull/17580).

## Declaring a setting

A setting is declared once, as a type alias in the `settings` namespace of a
`*_settings.h` header next to the code that uses it:

```cpp
namespace settings {
using RpcCookieFile = common::Setting<
    "-rpccookiefile=<loc>", fs::path, common::SettingOptions{.legacy = true},
    "Location of the auth cookie. Relative paths will be prefixed by a net-specific datadir location. (default: data dir)">
    ::Category<OptionsCategory::RPC>;
} // namespace settings
```

The template parameters are the name of the setting (optionally followed by
`=` and a description of its value for the help output), the C++ type it is
retrieved as, options like `debug_only`, `network_only` and `sensitive`, and
the help text. Other properties are added with accessors after the
declaration, most often:

| Accessor | Purpose |
|----------|---------|
| `::Category<OptionsCategory::RPC>` | Section of the help output the setting is listed in |
| `::Default<value>` | Default value, returned when the setting is not specified, and formatted into the `%` specifier of the help text |
| `::HelpArgs<args...>` | Constants to format into a help text with `%` specifiers |

## Using a setting

```cpp
settings::RpcCookieFile::Register(argsman);
...
fs::path cookie_file{settings::RpcCookieFile::Get(args)};
```

`Get()` returns the declared type, so a setting can't be retrieved as different
types in different places by accident, and a misspelled setting name is a
compile error. It returns the declared default if the setting was not
specified, or otherwise a default-constructed value.

## Choosing a type

| Type | Use for |
|------|---------|
| `bool` | Settings that are on or off |
| integer types | Numbers |
| `std::string`, `fs::path` | Text and paths |
| `std::optional<T>` | Settings without a simple default, or where code needs to know whether the setting was specified. It is `nullopt` if it was not |
| `std::vector<T>` | List settings, which can be specified more than once |

## Legacy settings

A setting declared with `SettingOptions{.legacy = true}` accepts any value on
the command line, and the value is converted to the declared type when it is
retrieved, the way `ArgsManager::GetArg()`, `GetIntArg()`, `GetBoolArg()` and
`GetArgs()` convert values. For example `-foo=abc` is 0 if `-foo` is an
integer setting and false if it is a bool setting. Settings that existed
before the `Setting` class are legacy settings, so their behavior is
unchanged.

Code that used to retrieve one setting as different types can use the
`As<T>` accessor of a legacy setting, and `Value()` returns the stored JSON
value. These mark places to clean up, and should not be used in new code.

## Checked settings

A setting declared without the `legacy` option is a checked setting. Its
values are checked against its type when the command line and configuration
files are parsed, and a value that is not valid for the type is an error at
startup:

```
Error: Error parsing command line arguments: Cannot set -foo value to 'abc'. It must be set to an integer.
```

A setting can be specified in four ways, and its type determines which of
them it accepts:

| Term | Syntax | `bool` | integer | `std::string`, `fs::path` |
|------|--------|:------:|:-------:|:-------------------------:|
| Set to a value | `-foo=value` | `0` or `1` | an integer in range | anything |
| Enabled | `-foo` | true | error | error |
| Disabled | `-nofoo` | false | 0 | empty |
| Unset | `-foo=` | default | default | default |

An unset setting is retrieved as if it had not been specified. Because an
empty value is a way to specify that, `-foo=` on the command line goes back
to the default even if the configuration file has a value. Disabling can be
turned off for a setting with `SettingOptions{.allow_disabled = false}`.

Values in the `settings.json` file are checked when the file is read.

Removing `.legacy = true` from an existing declaration changes which values
the setting accepts, so it is a behavior change that needs a release note.
