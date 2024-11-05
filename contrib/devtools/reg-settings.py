from __future__ import annotations
import argparse
import collections
import enum
import os
import re
import subprocess
from dataclasses import dataclass, field

@dataclass
class Call:
    file: str
    position: int
    call_text: str
    obj_name: str
    arg_name: str
    context: str
    namespace: str

class DataType(int, enum.Enum):
    STRING_LIST = 1
    STRING = 2
    PATH = 3
    INT = 4
    BOOL = 5
    DISABLED = 6
    UNSET = 7

# What default value is returned by a particular GetArg call when the setting is
# unset. Either a string containing a c++ expression, or True to indicate it
# returns whatever the default-constructed value for the setting type is (e.g.
# the empty vector, or string, or path) or False to indicate it is a
# single-argument GetArg, GetIntArg, or GetBoolArg call returning std::nullopt.
DefaultValue = str | bool

@dataclass
class SettingType:
    """Information about one C++ setting type (one "using FooSetting =
    Setting<...>" declaration in the output). There is usually just a single
    SettingType for each setting, but if a setting is registered multiple times
    there will be multiple SettingsType instances. Also if is a setting is
    retrieved with inconsistent types there will be different SettingType
    instances for each type."""
    name: str
    primary: bool = False
    defaults: set[DefaultValue] = field(default_factory=set)
    """Set of default arguments passed to GetArg() calls for this setting."""
    default_value: DefaultValue = False
    includes: set[str] = field(default_factory=set)
    """Include paths needed in setting file for default expressions"""
    default_fn: bool = False
    """Whether needs to use DefaultFn<> instead of Default<> because default value is not constexpr"""

@dataclass
class AddArg:
    call: Call
    summary: str
    help_text: str
    help_args: tuple[str, ...]
    flags: str
    category: str
    include_path: str | None = None
    """Path to _settings.h file defining setting"""
    rel_include_path: str | None = None
    data_types: dict[DataType | str, SettingType] = field(default_factory=dict)
    includes: set[str] = field(default_factory=set)
    """Include paths needed in setting file for help format variables"""
    help_fn: bool = False
    """Whether needs to use HelpFn<> instead of HelpArgs<> because help arguments are not not constexpr"""
    extern_args: list[str] = field(default_factory=list)
    """List of external arguments needed to forwarded from Setting::Register to HelpFn to format the help string."""
    hidden_args: list[AddArg] | None = None
    """One AddArg object is produced for each argument listed in a single
    AddHiddenArgs({...}) call, but all the AddArg objects from the same call a
    hidden_args member pointing to a shared list of related AddArgs."""
    nonhidden_arg: AddArg | None = None
    """Reference to duplicate nonhidden argument, if this is a hidden argument duplicating a non-hidden one."""
    error: str | None = None
    """Reason the AddArg call can't be replaced, reported if it is replaced."""
    fake: bool = False
    """If true, AddArg object does not correspond to real AddArg call, and is
    used to retrieve test settings that are never registered."""

@dataclass
class GetArg:
    call: Call
    function_name: str
    data_type: DataType | str
    default_value: DefaultValue
    nots: int
    add: AddArg | None = None

@dataclass
class Setting:
    arg_name: str
    adds: list[AddArg] = field(default_factory=list)
    gets: list[GetArg] = field(default_factory=list)

@dataclass
class Range:
    start: int
    end: int | None

def get_files_with_args(src_dir: str) -> list[str]:
    # Run git grep to find files containing AddArg/GetArg/GetIntArg/GetBoolArg/GetArgs
    result = subprocess.run(
        [
            "git", "grep", "-l", r"AddArg(\|AddHiddenArgs(\|GetArg(\|GetArg<\|GetPathArg(\|GetIntArg(\|GetBoolArg(\|GetArgs(\|IsArgSet(\|IsArgNegated(", "--", src_dir
        ],
        capture_output=True,
        text=True
    )
    # Skip the Setting class test, which calls ArgsManager methods on purpose
    # to check that Setting methods return the same values.
    return [path for path in result.stdout.splitlines() if path != "src/test/setting_tests.cpp"]

# Converts something like:
#   '("-foo", strprintf("helptext %i", DEFAULT), ArgsManager::ALLOW_ANY | ArgsManager::DISALLOW_NEGATION, OptionsCategory::OPTIONS)'
# into:
#   (125, ['"-foo"', ' strprintf("helptext %i", DEFAULT', ' ArgsManager::ALLOW_ANY | ArgsManager::DISALLOW_NEGATION', ' OptionsCategory::OPTIONS'])
def parse_function_args(arg_str: str) -> tuple[int, list[str]]:
    args: list[str] = []
    stack: list[str] = []
    quot = False
    escape = False
    for pos, c in enumerate(arg_str):
        if escape:
            escape = False
        elif quot and c == "\\":
            escape = True
        elif c == '"':
            quot = not quot
        if quot:
            pass
        elif c == "(":
            stack.append(")")
            if len(stack) == 1: continue
        elif c == "{":
            stack.append("}")
            if len(stack) == 1: continue
        elif c == stack[-1]:
            stack.pop()
            if not stack: break
        elif c == "," and len(stack) == 1:
            args.append("")
            continue
        if not args: args.append("")
        args[-1] += c
    return pos, args

def parse_calls(file_path: str) -> tuple[list[AddArg], list[GetArg]]:
    adds: list[AddArg] = []
    gets: list[GetArg] = []
    context = get_file_context(file_path)
    namespace = get_file_namespace(file_path)
    with open(file_path, 'r') as f:
        content = f.read()
    summary_pattern = "|".join(['"'] + list(SUMMARY_CONSTANTS))
    for match in re.finditer(rf'\b(\w+)\.AddArg\(({summary_pattern})', content):
        call_len, (summary, help_text, flags, category) = parse_function_args(content[match.start(2)-1:])
        # The summary is normally a string literal starting with the setting
        # name. It can also be one of the constants in SUMMARY_CONSTANTS.
        arg_name_match = re.match(r'"([^"=(]+).*', SUMMARY_CONSTANTS.get(summary.strip(), summary))
        assert arg_name_match
        call = Call(
            file=file_path,
            position=match.start(),
            call_text=content[match.start():match.start(2)+call_len],
            obj_name=match.group(1),
            arg_name=arg_name_match.group(1),
            context=context,
            namespace=namespace,
        )
        help_text=help_text.strip()
        help_args: list[str] = []
        error = None
        if m := re.match(r"strprintf\(", help_text):
            help_len, help_args = parse_function_args(help_text[m.end()-1:])
            # Fail if anything follows the strprintf() call, like a string
            # appended with +, instead of silently dropping it from the help.
            trailing = help_text[m.end() + help_len:].strip()
            if trailing:
                error = f"{file_path}: unsupported help text for {summary.strip()}, unexpected {trailing!r} after strprintf() call"
            help_text = help_args[0].strip()
            help_args = [a.strip() for a in help_args[1:]]
        adds.append(AddArg(
            call=call,
            summary=summary.strip(),
            help_text=help_text,
            help_args=tuple(help_args),
            flags=flags.strip(),
            category=category.strip(),
            error=error,
        ))
        if summary.strip() in SUMMARY_CONSTANTS:
            adds[-1].includes.add(SUMMARY_INCLUDE)
    for match in re.finditer(r'( *)\b(\w+)\.AddHiddenArgs\((\{)', content):
        call_len, call_args = parse_function_args(content[match.start(3):])
        hidden_args: list[AddArg] = []
        for summary in call_args:
            summary = summary.strip()
            if not summary: continue
            arg_name_match = re.match(r'"([^"=(]+).*', summary)
            assert arg_name_match
            call = Call(
                file=file_path,
                position=match.start(),
                call_text=content[match.start():match.start(3)+call_len+2],
                obj_name=match.group(2),
                arg_name=arg_name_match.group(1),
                context=context,
                namespace=namespace,
            )
            hidden_args.append(AddArg(
                call=call,
                summary=summary,
                help_text="",
                help_args=(),
                flags="ArgsManager::ALLOW_ANY",
                category="OptionsCategory::HIDDEN",
                hidden_args=hidden_args,
            ))
            adds.append(hidden_args[-1])

    for match in re.finditer(r'(!*)\b(?:((?:\w|\.|->|\(\))+)(\.|->))?(GetArg|GetPathArg|GetIntArg|GetBoolArg|GetArgs|IsArgSet|IsArgNegated)(?:<([\w:]+)>)?\((.)', content):
        call_len, call_args = parse_function_args(content[match.start(6)-1:])
        if not call_args: continue
        nots, obj_name, op, function_name, template_arg, _ = match.groups()
        if op == "->":
            obj_name = f"*{obj_name}"
        elif obj_name is None:
            obj_name = "*this"
        arg_name = ""
        if m := re.match('^"(.*)"$', call_args[0].strip()):
            arg_name = m.group(1)
        call = Call(
            file=file_path,
            position=match.start(),
            call_text=content[match.start():match.start(6)+call_len],
            obj_name=obj_name,
            arg_name=arg_name,
            context=context,
            namespace=namespace,
        )
        data_type = (DataType.STRING_LIST if function_name == "GetArgs" else
                     DataType.STRING if function_name == "GetArg" else
                     DataType.PATH if function_name == "GetPathArg" else
                     DataType.INT if function_name == "GetIntArg" else
                     DataType.BOOL if function_name == "GetBoolArg" else
                     DataType.DISABLED if function_name == "IsArgNegated" else
                     DataType.UNSET if function_name == "IsArgSet" else
                     None)
        assert data_type
        default_arg = call_args[1].strip() if len(call_args) > 1 else None
        # Override data_type if templated GetArg<T> is called, with T either
        # specified explicitly or deduced from a nonstring default value.
        if template_arg is not None:
            assert function_name == "GetArg"
            data_type = template_arg
        elif default_arg is not None and function_name == "GetArg":
            for pattern, options in ARG_PATTERNS.items():
                if options.ctype and re.search(pattern, default_arg):
                     data_type = options.ctype
        default_value = (
            True if data_type == DataType.STRING and default_arg == '""' else
            True if data_type == DataType.INT and default_arg == "0" else
            True if data_type == DataType.BOOL and default_arg == "false" else
            default_arg if default_arg is not None else
            False if isinstance(data_type, str) or data_type in (DataType.STRING, DataType.INT, DataType.BOOL) else
            True if data_type in (DataType.PATH, DataType.STRING_LIST, DataType.DISABLED, DataType.UNSET) else
            None)
        assert default_value is not None
        gets.append(GetArg(call=call, function_name=function_name, data_type=data_type, default_value=default_value, nots=len(match.group(1))))
    return adds, gets

def make_setting(settings: dict[str, Setting], call: Call) -> Setting:
    name = call.arg_name.lstrip("-")
    if name in settings:
        setting = settings[name]
    else:
        setting = settings[name] = Setting(name)
    return setting

def flags_to_options(flag_str: str) -> list[str]:
    flags = set()
    for flag in flag_str.split("|"):
        flag = flag.strip()
        if flag: flags.add(flag)

    def pop(flag):
        if flag in flags:
            flags.remove(flag)
            return True
        return False

    options = [".legacy = true"]
    if pop("ArgsManager::DEBUG_ONLY"):
        options.append(".debug_only = true")
    if pop("ArgsManager::NETWORK_ONLY"):
        options.append(".network_only = true")
    if pop("ArgsManager::SENSITIVE"):
        options.append(".sensitive = true")
    if pop("ArgsManager::DISALLOW_NEGATION"):
      options.append(".allow_disabled = false")
    if pop("ArgsManager::DISALLOW_ELISION"):
        options.append(".allow_enabled = false")
    pop("ArgsManager::ALLOW_ANY")
    if flags:
        raise Exception(f"Unknown flags {flags!r}")
    return options

def collect_argument_information(src_dir: str) -> dict[str, Setting]:
    files = get_files_with_args(src_dir)
    settings: dict[str, Setting] = {}
    for file in files:
        adds, gets = parse_calls(file)
        for add in adds:
            setting = make_setting(settings, add.call)
            setting.adds.append(add)
        for get in gets:
            setting = make_setting(settings, get.call)
            setting.gets.append(get)

    for arg_name, setting in settings.items():
        # Find duplicate hidden/nonhidden settings
        for hadd in setting.adds:
            if hadd.hidden_args is not None:
                for add in setting.adds:
                    if add.hidden_args is None and add.call.context == hadd.call.context and add.call.arg_name == hadd.call.arg_name:
                        hadd.nonhidden_arg = add
                        break

        # Link GetArg/AddArg calls. If any GetArg calls don't have associated
        # AddArg calls (only happens in tests) create fake AddArg objects.
        for add in setting.adds:
            for get in setting.gets:
                if get.add is None and same_context(add, get):
                    get.add = add
        fake_adds: dict[tuple[str, str], AddArg] = {} # map of (file path, arg name) -> AddArg
        for get in setting.gets:
            if get.add is None and get.call.arg_name:
                key = get.call.file, get.call.arg_name
                if key in fake_adds:
                    get.add = fake_adds[key]
                else:
                    add = AddArg(call=get.call, summary=f'"{get.call.arg_name}"', help_text="", help_args=(), flags="", category="", fake=True)
                    get.add = fake_adds[key] = add
                    setting.adds.append(add)

        # Figure out setting types and default values.
        setting_name = setting_type_name(arg_name)
        counter: collections.Counter = collections.Counter()
        for add in setting.adds:
            add.include_path = settings_header(add, setting)
            add.rel_include_path = re.sub("^src/", "", add.include_path)
            key = add.call.context, arg_name
            add_setting_name = setting_name
            if add.hidden_args is None:
                counter[key] += 1
                if counter[key] > 1: add_setting_name += str(counter[key])
            elif add.nonhidden_arg is not None:
                continue
            elif any(other.hidden_args is None and not other.fake for other in setting.adds):
                # Setting is registered as hidden here, and registered as
                # non-hidden by code which can't share a declaration with this
                # code (a different program, or code that can't be included).
                add_setting_name += "Hidden"
            for get in setting.gets:
                if not same_context(add, get):
                    continue
                if get.data_type in add.data_types:
                    setting_type = add.data_types[get.data_type]
                else:
                    setting_type = add.data_types[get.data_type] = SettingType(add_setting_name)
                setting_type.defaults.add(get.default_value)

            # Clean up data types. Add if empty, remove if redundant, set primary
            if len(add.data_types) == 0:
                add.data_types[DataType.UNSET] = SettingType(add_setting_name)
            add.data_types[min((isinstance(dt, str), dt) for dt in add.data_types.keys())[1]].primary = True
            for data_type in (DataType.DISABLED, DataType.UNSET):
                if data_type in add.data_types and not add.data_types[data_type].primary:
                    del add.data_types[data_type]

            for data_type, setting_type in add.data_types.items():
                # If same setting is retrieved as different types, no separate
                # setting is declared for the other types. They are accessed
                # through the primary setting as Primary::As<T>, so they can't
                # get out of sync with it.
                if not setting_type.primary:
                    setting_type.name += "::" + as_accessor(type_ctype(data_type, setting_type))
                    # As<T> does not inherit the primary default value, which
                    # has a different type, so defaults are passed by callers.
                    continue
                # Only set ::Default<> if there are no GetArg calls returning
                # std::optional and there is a single consistent default.
                if False not in setting_type.defaults:
                    defaults = set()
                    for default_value in setting_type.defaults:
                        if isinstance(default_value, str):
                            for pattern, options in ARG_PATTERNS.items():
                                if re.search(pattern, default_value) and options.extern:
                                    # Treat a GetArg() default argument with
                                    # extern=True the same as not specifying any
                                    # default. extern=True indicates argument is
                                    # non-constant and can't be embedded into
                                    # the SettingType with ::Default or
                                    # ::DefaultFn.
                                    default_value = False
                                    break
                                if pattern == default_value and options.namespace:
                                    default_value = f"{options.namespace}::{default_value}"
                                    break
                        defaults.add(default_value)
                    if len(defaults) == 1:
                        default_value = next(iter(defaults))
                        assert default_value is not None
                        setting_type.default_value = default_value

                # Check if default setting value requires any includes or DefaultFn lambda
                for pattern, options in ARG_PATTERNS.items():
                    if isinstance(setting_type.default_value, str) and re.search(pattern, setting_type.default_value):
                        if options.include_path:
                            setting_type.includes.add(options.include_path)
                        if options.runtime:
                            setting_type.default_fn = True
                        assert not options.extern

            # Check if help string formatting requires any includes or external variables.
            for pattern, options in ARG_PATTERNS.items():
                if re.search(pattern, add.help_text) or any(re.search(pattern, a) for a in add.help_args):
                    if options.include_path:
                        add.includes.add(options.include_path)
                    if options.runtime:
                        add.help_fn = True
                    if options.extern:
                        add.extern_args.append(pattern)

    return settings

def type_ctype(data_type: DataType | str, setting_type: SettingType) -> str:
    ctype = (data_type if isinstance(data_type, str) else
              "std::vector<std::string>" if data_type == DataType.STRING_LIST else
              "std::string" if data_type == DataType.STRING else
              "fs::path" if data_type == DataType.PATH else
              "int64_t" if data_type == DataType.INT else
              "bool" if data_type == DataType.BOOL else
              "common::Disabled" if data_type == DataType.DISABLED else
              PRESENCE_ONLY_TYPES.get(setting_type.name.split("::")[0], "common::Unused") if data_type == DataType.UNSET else
              None)
    assert ctype
    if False in setting_type.defaults:
        ctype = f"std::optional<{ctype}>"
    return ctype

def as_accessor(ctype: str) -> str:
    return f"As<{ctype}>"

def setting_type_name(arg_name: str) -> str:
    """Return CamelCase type name for a setting. Every setting name needs a
    NAME_MAP entry, because word boundaries in names like "rpcmaxconnections"
    can't be guessed. Fail instead of falling back to a guess, so a new setting
    can't silently get a badly capitalized name."""
    # Calls with names computed at runtime are collected under an empty name
    # and are never converted, so they don't need a type name.
    if not arg_name: return ""
    words = arg_name.split('-')
    missing = [word for word in words if word not in NAME_MAP]
    if missing:
        raise Exception(f"Setting name {arg_name!r} has no NAME_MAP entry for {missing!r}. Add one to choose its CamelCase type name.")
    return ''.join(NAME_MAP[word] for word in words)

def setting_definitions(add: AddArg) -> tuple[list[str], set[str]]:
    defs = []
    includes = set()
    # If this is hidden argument and there is non-hidden argument with the same
    # name and type information no need to output a separate definition.
    if add.nonhidden_arg is None:
        includes.update(add.includes)
        # Generate setting definition for a given setting name and type.
        for _, data_type, setting_type in sorted((isinstance(dt, str), dt, st) for dt, st in add.data_types.items()):
            includes.update(setting_type.includes)
            if not setting_type.primary: continue
            ctype = type_ctype(data_type, setting_type)
            help_str = ""
            if setting_type.primary and add.help_text:
                help_str = f",\n    {add.help_text}"
            extra = ""
            help_args = ', '.join(a for a in add.help_args)
            default_arg = (setting_type.default_value if setting_type.default_value is not True else
                            '""' if data_type == DataType.STRING else
                            "0" if data_type == DataType.INT else
                            "false" if data_type == DataType.BOOL else
                            f"{ctype}{{}}")
            if setting_type.default_value is True and (not help_args or help_args != default_arg):
                default_arg = False
            if default_arg:
                namespace = get_file_namespace(add.include_path)
                prefix = f"{namespace}::"
                if default_arg.startswith(prefix):
                    default_arg = default_arg[len(prefix):]
                if setting_type.default_fn:
                    extra += f"\n    ::DefaultFn<[] {{ return {default_arg}; }}>"
                else:
                    extra += f"\n    ::Default<{default_arg}>"
            if ((help_args and setting_type.primary) or default_arg) and help_args != default_arg:
                if add.help_fn or add.extern_args:
                    lambda_args = ", ".join(f"const auto& {a}" for a in ["help"] + add.extern_args)
                    extra += f"\n    ::HelpFn<[]({lambda_args}) {{ return help.Format({help_args}); }}>"
                else:
                    extra += f"\n    ::HelpArgs<{help_args}>"
            if add.category and add.category != "OptionsCategory::OPTIONS" and setting_type.primary:
                    extra += f"\n    ::Category<{add.category}>"
            options = flags_to_options(add.flags)
            # Writing common::SettingOptions{...} instead of just {...}
            # should be unneccesary because latter is valid initialization
            # syntax in C++20, but unfortunately it is only supported as of
            # clang 18. clang 17 and early versions do not seem to allow
            # using designated initializers to initialize template
            # parameters.
            options_str = f"common::SettingOptions{{{', '.join(options)}}}" if options else ""
            defs.append(f"\nusing {setting_type.name} = common::Setting<\n    {add.summary}, {ctype}, {options_str}{help_str}>{extra};\n")
    return defs, includes

def settings_namespace(from_namespace: str, to_namespace: str) -> str:
    """Return prefix needed to refer to the settings namespace nested in
    to_namespace from code in from_namespace."""
    if from_namespace == to_namespace:
        return "settings::"
    if to_namespace:
        return f"{to_namespace}::settings::"
    # Code in a namespace with its own nested settings namespace needs to
    # qualify references to the global one.
    return "::settings::"

def addarg_replacement(add: AddArg, call_text: str) -> str:
    """Return text to replace an AddArg or AddHiddenArgs call with. call_text
    is the current text of the call, which for AddHiddenArgs calls listing
    more than one setting can be different from the original text, if other
    settings in the list were replaced already."""
    if add.hidden_args is None:
        return register_str(add)
    # Replace one setting in the AddHiddenArgs({...}) list with a Register()
    # call placed before the AddHiddenArgs call, leaving the other settings in
    # the list. Drop the AddHiddenArgs call when the list is empty.
    hidden_match = re.match(" *", call_text)
    assert hidden_match
    spaces = hidden_match.group()
    new_call = f"{spaces}{register_str(add.nonhidden_arg or add, hidden=add.nonhidden_arg is not None)}"
    entry = re.escape(add.summary)
    remaining, count = re.subn(rf"\n *{entry},? *(?=\n)", "", call_text)       # entry on its own line
    if not count: remaining, count = re.subn(rf"{entry}, *", "", call_text)   # first entries on a line
    if not count: remaining, count = re.subn(rf",? *{entry}", "", call_text)  # last entry on a line
    assert count == 1, (add.summary, call_text)
    if not re.search(r"\{\s*\}", remaining):
        new_call += f";\n{remaining.rstrip(';')}"
    return new_call

def arg_name(add: AddArg) -> str:
    return next(st.name for st in add.data_types.values() if st.primary)

def register_str(add: AddArg, hidden: bool=False) -> str:
    register_args = ", ".join([add.call.obj_name] + add.extern_args)
    return f"settings::{arg_name(add)}{'::Hidden' if hidden else ''}::Register({register_args})"

def getarg_replacement(get: GetArg) -> str:
    assert get.add
    setting_type = get.add.data_types.get(get.data_type) or next(st for st in get.add.data_types.values() if st.primary)
    default_arg = suffix = ""
    if get.data_type == DataType.UNSET:
        method = "Value"
        suffix = ".isNull()"
    elif get.data_type == DataType.DISABLED:
        method = "Value"
        suffix = ".isFalse()"
    else:
        method = "Get"
        if get.default_value and not setting_type.default_value:
            default_arg = (get.default_value if get.default_value is not True else
                           '""' if get.data_type == DataType.STRING else
                           "0" if get.data_type == DataType.INT else
                           "false" if get.data_type == DataType.BOOL else "{}")
            default_arg = f", {default_arg}"
    new_call = ((get.nots + (get.data_type == DataType.UNSET)) % 2) * "!"
    new_call += settings_namespace(get.call.namespace, get.add.call.namespace)
    new_call += f"{setting_type.name}::{method}({get.call.obj_name}{default_arg}){suffix}"
    return new_call

def add_to_file(file_path: str, local_include: list[str], system_include: list[str]=[], defs: list[str]=[]):
    if os.path.exists(file_path):
        with open(file_path, 'r') as f:
            lines = f.readlines()
    else:
        guard = "BITCOIN_" + re.sub("^src/", "", file_path).replace('/', '_').replace('.', '_').replace('-', '_').upper()
        lines = [
            "// Copyright (c) The Bitcoin Core developers\n"
            "// Distributed under the MIT software license, see the accompanying\n"
            "// file COPYING or https://opensource.org/license/mit.\n"
            "\n"
            f"#ifndef {guard}\n"
            f"#define {guard}\n"
            "\n"
        ]
        namespace = get_file_namespace(file_path)
        if namespace:
            lines.extend([
                f"namespace {namespace} {{\n",
                f"}} // namespace {namespace}\n"
            ])
        lines.extend(["\n", f"#endif // {guard}\n"])

    # Setting definitions go in a settings namespace which by convention
    # contains nothing else, nested in the file's namespace if it has one. Add
    # it at the end of the file if it isn't there yet.
    if defs and "namespace settings {\n" not in lines:
        end = max(i for i, line in enumerate(lines) if line != "\n" and not line.startswith("#endif") and not line.startswith("} // namespace ")) + 1
        blank = [] if lines[end - 1].endswith("\n\n") else ["\n"]
        lines[end:end] = blank + ["namespace settings {\n", "\n", "} // namespace settings\n"]

    # Identify include blocks and their positions
    blocks: list[Range] = []
    self_include = f"#include <{file_path.replace('src/', '').replace('.cpp', '.h')}>"
    first = last = None
    for i, line in enumerate(lines):
        if line.startswith('#include') and "IWYU pragma: keep" not in line and not line.startswith(self_include):
            if not blocks or blocks[-1].end is not None:
                blocks.append(Range(i, None))
        elif blocks and blocks[-1].end is None:
            blocks[-1].end = i

        if first is None and not line.startswith("//") and not line.startswith("#ifndef") and not line.startswith("#define") and line != "\n":
            first = i
        if line != "\n" and not line.startswith("#endif") and not line.startswith("} // namespace "):
            last = i + 1

    if len(blocks) == 0:
        # If there are no include blocks, add an empty one where includes should go.
        assert first
        assert last
        m = min(first, last)
        blocks.append(Range(m, m))
    if len(blocks) == 1:
        # If there's only one include block, hard to tell if it is contains
        # local or system includes, but reasonably heuristic is to assume it
        # contains local includes in .cpp files and system includes in .h files.
        if file_path.endswith(".cpp"):
            assert blocks[0].end
            blocks.append(Range(blocks[0].end, blocks[0].end))
        else:
            blocks.insert(0, Range(blocks[0].start, blocks[0].start))

    if defs:
        # Insert before the blank line that precedes the closing brace.
        close = lines.index("} // namespace settings\n")
        lines[close - 1:close - 1] = defs

    # Skip includes a source file already has in another include block, like
    # an include added by hand next to bitcoin-build-config.h. Headers the
    # script writes have no such includes, and the block heuristic above can
    # take their only block for the system block, so they are left alone.
    def elsewhere(block: Range) -> set[str]:
        if not file_path.endswith(".cpp"):
            return set()
        return set(line for i, line in enumerate(lines) if line.startswith("#include") and not block.start <= i < block.end)

    system_includes = set(f"#include <{i}>\n" for i in system_include) - elsewhere(blocks[1])
    if system_includes:
        existing_includes = lines[blocks[1].start:blocks[1].end]
        # Add extra newline after system includes if they are new
        tail = ["\n"] if blocks[1].start == blocks[1].end == first else []
        lines[blocks[1].start:blocks[1].end] = sorted(system_includes | set(existing_includes)) + tail

    local_includes = set(f"#include <{i}>\n" for i in local_include) - elsewhere(blocks[0])
    if local_includes:
        existing_includes = lines[blocks[0].start:blocks[0].end]
        # Add extra newline after local includes if they are new and system includes are present
        tail = ["\n"] if blocks[0].start == blocks[0].end and (system_includes or blocks[1].start != blocks[1].end) else []
        lines[blocks[0].start:blocks[0].end] = sorted(local_includes | set(existing_includes)) + tail

    with open(file_path, 'w') as f:
        f.writelines(lines)

def replace_in_file(file_path: str, old: str, new: str, replacements: list[tuple[str, str]] | None=None):
    with open(file_path, 'r') as f:
        content = f.read()
    if replacements is not None:
        # Update list of past replacments, needed if replacements within a
        # file can be contained within each other
        for o, n in replacements:
            old = old.replace(o, n)
            new = new.replace(o, n)
        replacements.append((old, new))
    new_content = content.replace(old, new)
    with open(file_path, 'w') as f:
        f.write(new_content)

def is_test_only(setting: Setting) -> bool:
    """Return whether a setting is only registered and retrieved in test code."""
    paths = [add.call.file for add in setting.adds] + [get.call.file for get in setting.gets]
    return all(path.startswith(("src/test/", "src/qt/test/", "src/wallet/test/")) for path in paths)

def modify_source_files(settings: dict[str, Setting], only: list[str] | None = None, tests_only: bool = False, commit_each: bool = False):
    """Replace AddArg and GetArg calls with Setting calls and add Setting
    declarations. If only is specified, only settings with those names are
    replaced, and everything else is left alone. If commit_each is true, a
    scripted-diff commit is made after replacing each setting, except that
    settings which are only used in test code are replaced in a single
    commit. If tests_only is true, only those settings are replaced.

    Replacing settings one at a time in separate runs of the script, in any
    order, gives the same result as replacing them all in one run, because
    each replacement only depends on the current text of the calls it
    replaces."""
    # map file path->list of (old, new) tuples with GetArg->Get replacements made so far
    replacements: dict[str, list[tuple[str, str]]] = collections.defaultdict(list)
    # map id of shared AddArg.hidden_args list->current text of the AddHiddenArgs call
    hidden_calls: dict[int, str] = {}

    if only is not None:
        unknown = [name for name in only if name.lstrip("-") not in settings]
        if unknown:
            raise Exception(f"No AddArg or GetArg calls found for settings {unknown!r}")

    # Replace settings used outside of tests first, then settings only used in
    # tests, so the result is the same whether they are replaced in one run or
    # in separate runs.
    test_settings = [setting for setting in settings.values() if setting.arg_name and is_test_only(setting)]
    other_settings = [setting for setting in settings.values() if setting.arg_name and not is_test_only(setting)]
    new_test_headers: list[str] = []
    for setting in other_settings + test_settings:
        test_only = setting in test_settings
        if tests_only and not test_only: continue
        if only is not None and setting.arg_name not in [name.lstrip("-") for name in only]: continue
        new_headers: list[str] = new_test_headers if test_only else []
        for add in setting.adds:
            if add.error: raise Exception(add.error)
            if not add.fake:
                call_text = add.call.call_text
                if add.hidden_args is not None:
                    call_text = hidden_calls.get(id(add.hidden_args), call_text)
                new_text = addarg_replacement(add, call_text)
                replace_in_file(add.call.file, call_text, new_text)
                if add.hidden_args is not None:
                    # Remember the remaining AddHiddenArgs call, if any.
                    hidden_calls[id(add.hidden_args)] = new_text.partition(";\n")[2]
            assert add.rel_include_path
            add_to_file(add.call.file, [add.rel_include_path])

            for get in setting.gets:
                if get.add is add:
                    replace_in_file(get.call.file, get.call.call_text, getarg_replacement(get),
                                    replacements[get.call.file])
                    assert get.add.rel_include_path
                    add_to_file(get.call.file, [get.add.rel_include_path])

            defs, def_includes = setting_definitions(add)
            if defs:
                assert add.include_path
                if not os.path.exists(add.include_path) and add.include_path not in new_headers:
                    new_headers.append(add.include_path)
                add_to_file(add.include_path,
                            [include for include in def_includes | {"common/setting.h"}],
                            ["string", "vector"], defs)

        if commit_each and not test_only:
            commit_setting(setting, new_headers)

    if commit_each:
        commit_changes("scripted-diff: Use Setting types for settings only used in tests", ["--tests-only"], new_test_headers)

def commit_setting(setting: Setting, new_headers: list[str]):
    """Commit changes replacing one setting as a scripted-diff commit, which
    can be verified by running this script with --setting on the parent
    commit."""
    names = sorted({f"settings::{arg_name(add.nonhidden_arg or add)}" for add in setting.adds})
    commit_changes(f"scripted-diff: Use {', '.join(names)} for -{setting.arg_name}", [f"--setting=-{setting.arg_name}"], new_headers)

def commit_changes(subject: str, script_args: list[str], new_headers: list[str]):
    """Commit current changes as a scripted-diff commit with the given subject,
    which can be verified by running this script with script_args on the
    parent commit."""
    if new_headers:
        subprocess.run(["git", "add", "-N"] + new_headers, check=True)
    if not subprocess.run(["git", "status", "--porcelain", "--untracked-files=no"], stdout=subprocess.PIPE, check=True).stdout:
        return
    script = [f"python contrib/devtools/reg-settings.py {' '.join(script_args)}"]
    if new_headers:
        script.append(f"git add -N {' '.join(new_headers)}")
    msg = (f"{subject}\n\n"
           "-BEGIN VERIFY SCRIPT-\n" + "\n".join(script) + "\n-END VERIFY SCRIPT-\n")
    # Text to add to each commit message can be passed in the environment.
    if trailer := os.environ.get("EXPORT_COMMIT_TRAILER"):
        msg += f"\n{trailer}\n"
    subprocess.run(["git", "commit", "-q", "-a", "-m", msg], check=True)

# Settings registered in init.cpp whose declarations go in a header chosen by
# hand, because several files read them and none of them is the obvious owner.
# Keys are setting names without the leading dash.
SETTINGS_HEADER_OVERRIDES: dict[str, str] = {
    # Read by name in zmqnotificationinterface.cpp.
    "zmqpubhashblock": "src/zmq/zmqnotificationinterface_settings.h",
    "zmqpubhashblockhwm": "src/zmq/zmqnotificationinterface_settings.h",
    "zmqpubhashtx": "src/zmq/zmqnotificationinterface_settings.h",
    "zmqpubhashtxhwm": "src/zmq/zmqnotificationinterface_settings.h",
    "zmqpubrawblock": "src/zmq/zmqnotificationinterface_settings.h",
    "zmqpubrawblockhwm": "src/zmq/zmqnotificationinterface_settings.h",
    "zmqpubrawtx": "src/zmq/zmqnotificationinterface_settings.h",
    "zmqpubrawtxhwm": "src/zmq/zmqnotificationinterface_settings.h",
    "zmqpubsequence": "src/zmq/zmqnotificationinterface_settings.h",
    "zmqpubsequencehwm": "src/zmq/zmqnotificationinterface_settings.h",
}

# Test code, which reads settings without owning them, so it doesn't count as
# a reader when choosing where to declare a setting.
SETTINGS_HEADER_TEST_DIRS = ("src/test/", "src/bench/", "src/ipc/test/", "src/qt/test/", "src/wallet/test/")

# Directories whose headers init.cpp can't include, because the GUI and wallet
# are separate libraries. A setting read there stays in init_settings.h.
SETTINGS_HEADER_EXCLUDED_DIRS = ("src/qt/", "src/wallet/")

def settings_header_for(path: str) -> str:
    """Return the _settings.h header next to source file path. "args" and
    "settings" mean the same thing, so node/mempool_args.cpp gets
    node/mempool_settings.h, not node/mempool_args_settings.h."""
    return re.sub(r"(_args)?\.cpp$", "_settings.h", path)

def settings_header(add: AddArg, setting: Setting) -> str:
    """Return the path of the _settings.h header declaring a setting.

    A setting is declared next to the file that registers it, except for
    settings registered in init.cpp, which registers most node settings. Those
    are declared next to the file that reads them if init.cpp doesn't read
    them itself and exactly one other file does, so init_settings.h holds the
    settings init.cpp uses, and other code reading a setting includes a small
    header next to it."""
    default = settings_header_for(add.call.file)
    if add.call.file != "src/init.cpp" or add.fake:
        return default
    # A setting registered more than once, like a hidden copy of a setting
    # another program registers, keeps its declaration with the registration.
    if add.hidden_args is not None and sum(not other.fake for other in setting.adds) > 1:
        return default
    if setting.arg_name in SETTINGS_HEADER_OVERRIDES:
        return SETTINGS_HEADER_OVERRIDES[setting.arg_name]
    readers = {get.call.file for get in setting.gets
               if same_context(add, get) and not get.call.file.startswith(SETTINGS_HEADER_TEST_DIRS)}
    if len(readers) != 1 or add.call.file in readers:
        return default
    reader = readers.pop()
    if (not reader.endswith(".cpp") or reader.startswith(SETTINGS_HEADER_EXCLUDED_DIRS)
            or get_file_namespace(reader) != get_file_namespace(default)):
        return default
    return settings_header_for(reader)

def same_context(add, get):
    if add.call.context == get.call.context:
        return True
    if add.call.context == "main" and get.call.context == "gui" and not add.hidden_args:
        return True
    return False

def get_file_context(path):
    if path in ["src/bitcoin-cli.cpp"]: return "cli"
    if path in ["src/bitcoin-tx.cpp"]: return "tx"
    if path in ["src/bitcoin-util.cpp"]: return "util"
    if path in ["src/bitcoin-wallet.cpp", "src/wallet/wallettool.cpp", "src/wallet/dump.cpp"]: return "wallet-tool"
    if path in ["src/dummywallet.cpp"]: return "dummywallet"
    if path.startswith("src/qt/test/"): return "test"
    if path.startswith("src/qt/"): return "gui"
    if path in ["src/test/argsman_tests.cpp", "src/test/logging_tests.cpp,", "src/test/fuzz/system.cpp", "src/test/getarg_tests.cpp"]: return path
    if path in ["src/zmq/zmqnotificationinterface.cpp"]: return "test" # FIX
    return "main"

def get_file_namespace(path):
    if path.startswith("src/wallet/"): return "wallet"
    return ""

@dataclass
class PatternOptions:
    include_path: str | None = None
    runtime: bool = False
    extern: bool = False
    """extern=True for help arguments indiciates argument is non-constant
    constant, so will be formatted with ::HelpFn rather than ::HelpArgs.

    extern=True for default arguments indicates that GetArg() default argument is
    non-constant, so it can't be added to the SettingType with ::Default or
    ::DefaultFn and needs to be passed as a runtime argument to Get()"""
    namespace: str | None = None
    ctype: str | None = None
    """ctype overrides the C++ type used in the setting definition, instead of
    the default type inferred from the DataType (e.g. int64_t for INT). Useful
    when the actual constant has a narrower type like int."""

# Constants that can be passed to AddArg as the summary argument in place of a
# string literal, mapped to a string starting with the setting name. These are
# used for settings whose summary depends on the platform, so the setting can
# still be registered with one AddArg call and get one declaration.
# Types of settings that are only checked for being set, never retrieved with
# a GetArg call that would say what type they have. Other settings that are
# registered and not retrieved are declared with the common::Unused type.
PRESENCE_ONLY_TYPES = {
    "Help": "bool",
    "H": "bool",
    "Q": "bool",
    "CjdnsReachable": "bool",
    "CheckPoints": "bool",
    "LimitAncestorSize": "int64_t",
    "LimitDescendantSize": "int64_t",
}

SUMMARY_CONSTANTS = {
    "ONION_SUMMARY": '"-onion',
    "PROXY_SUMMARY": '"-proxy',
}
SUMMARY_INCLUDE = "init.h"

# Expression patterns to look for in AddArg / GetArg calls, and options
# controlling what to do when patterns are matched.
ARG_PATTERNS = {
    "CHECKLEVEL_DOC": PatternOptions(include_path="node/settings.h"),
    "DEFAULT_BYTES_PER_SIGOP": PatternOptions(include_path="policy/policy.h"),
    "DEFAULT_CHECKBLOCKS": PatternOptions(include_path="node/settings.h"),
    "DEFAULT_CHECKLEVEL": PatternOptions(include_path="node/settings.h"),
    "DEFAULT_MAX_HTTP_CONNECTIONS": PatternOptions(include_path="httpserver.h"),
    "DEFAULT_PEERBLOCKFILTERS": PatternOptions(include_path="net_processing.h"),
    "DEFAULT_PEERBLOOMFILTERS": PatternOptions(include_path="net_processing.h"),
    "MIN_DISK_SPACE_FOR_BLOCK_FILES": PatternOptions(include_path="node/settings.h"),
    "DEFAULT_FIXEDSEEDS": PatternOptions(include_path="net.h"),
    "DEFAULT_BLOCK_MAX_WEIGHT": PatternOptions(include_path="policy/policy.h"),
    "DEFAULT_BLOCK_RESERVED_WEIGHT": PatternOptions(include_path="policy/policy.h"),
    "DEFAULT_BLOCK_MIN_TX_FEE": PatternOptions(include_path="policy/policy.h"),
    "DEFAULT_RPC_DOC_CHECK": PatternOptions(include_path="rpc/util.h"),
    # Constants
    "BITCOIN_CONF_FILENAME": PatternOptions(include_path="common/args.h", runtime=True),
    "BITCOIN_PID_FILENAME": PatternOptions(include_path="init.h", runtime=True),
    "BITCOIN_SETTINGS_FILENAME": PatternOptions(include_path="common/args.h", runtime=True),
    "COOKIEAUTH_FILE": PatternOptions(extern=True),
    "CURRENCY_UNIT": PatternOptions(include_path="policy/feerate.h", runtime=True),
    "ONION_UNIX_HELP": PatternOptions(include_path="init.h"),
    "DEFAULT_ACCEPT_STALE_FEE_ESTIMATES": PatternOptions(include_path="policy/fees/block_policy_estimator.h"),
    "DEFAULT_ADDRESS_TYPE": PatternOptions(include_path="wallet/wallet.h"),
    "DEFAULT_ADDRMAN_CONSISTENCY_CHECKS": PatternOptions(include_path="addrman.h"),
    "DEFAULT_ASMAP_FILENAME": PatternOptions(include_path="init.h", runtime=True),
    "DEFAULT_AVOIDPARTIALSPENDS": PatternOptions(include_path="wallet/coincontrol.h", runtime=True),
    "DEFAULT_BENCH_FILTER": PatternOptions(runtime=True),
    "DEFAULT_BLOCKFILTERINDEX": PatternOptions(include_path="index/blockfilterindex.h", runtime=True),
    "DEFAULT_BLOCK_RECONSTRUCTION_EXTRA_TXN": PatternOptions(include_path="net_processing.h"),
    "DEFAULT_CHOOSE_DATADIR": PatternOptions(include_path="qt/intro.h"),
    "DEFAULT_COINSTATSINDEX": PatternOptions(include_path="index/coinstatsindex.h"),
    "DEFAULT_COLOR_SETTING": PatternOptions(runtime=True),
    "DEFAULT_DAEMON": PatternOptions(include_path="init.h"),
    "DEFAULT_DB_CACHE": PatternOptions(include_path="node/caches.h"),
    "DEFAULT_DEBUGLOGFILE": PatternOptions(include_path="logging.h", runtime=True),
    "DEFAULT_DISABLE_WALLET": PatternOptions(include_path="wallet/wallet.h", namespace="wallet"),
    "DEFAULT_HTTP_SERVER_TIMEOUT": PatternOptions(include_path="httpserver.h"),
    "DEFAULT_HTTP_THREADS": PatternOptions(include_path="httpserver.h", ctype="int"),
    "DEFAULT_HTTP_WORKQUEUE": PatternOptions(include_path="httpserver.h", ctype="int"),
    "DEFAULT_LISTEN": PatternOptions(include_path="net.h"),
    "DEFAULT_MAX_MEMPOOL_SIZE_MB": PatternOptions(include_path="kernel/mempool_options.h"),
    "DEFAULT_MAX_TRIES": PatternOptions(include_path="rpc/mining.h"),
    "DEFAULT_MAX_UPLOAD_TARGET": PatternOptions(include_path="net.h", runtime=True),
    "DEFAULT_MISBEHAVING_BANTIME": PatternOptions(include_path="banman.h"),
    "DEFAULT_NATPMP": PatternOptions(include_path="mapport.h"),
    "DEFAULT_NBLOCKS": PatternOptions(runtime=True),
    "DEFAULT_PERSIST_MEMPOOL": PatternOptions(include_path="node/mempool_persist_args.h", namespace="node"),
    "DEFAULT_PREVOUTFETCH_THREADS": PatternOptions(include_path="kernel/chainstatemanager_opts.h"),
    "DEFAULT_PRINT_MODIFIED_FEE": PatternOptions(include_path="node/settings.h"),
    "DEFAULT_PRIORITY": PatternOptions(runtime=True),
    "DEFAULT_RPC_REQ_ID": PatternOptions(runtime=True),
    "DEFAULT_SPLASHSCREEN": PatternOptions(include_path="qt/guiconstants.h"),
    "DEFAULT_STOPATHEIGHT": PatternOptions(include_path="node/kernel_notifications.h"),
    "DEFAULT_TOR_CONTROL": PatternOptions(include_path="torcontrol.h", runtime=True),
    "DEFAULT_TOR_CONTROL_PORT": PatternOptions(include_path="torcontrol.h"),
    "DEFAULT_TXINDEX": PatternOptions(include_path="index/txindex.h"),
    "DEFAULT_TXOSPENDERINDEX": PatternOptions(include_path="index/txospenderindex.h"),
    "DEFAULT_UIPLATFORM": PatternOptions(include_path="qt/bitcoingui.h", runtime=True),
    "DEFAULT_VALIDATION_CACHE_BYTES": PatternOptions(include_path="script/sigcache.h"),
    "DEFAULT_XOR_BLOCKSDIR": PatternOptions(include_path="kernel/blockmanager_opts.h"),
    "DEFAULT_ZMQ_SNDHWM": PatternOptions(include_path="zmq/zmqabstractnotifier.h"),
    "LIST_CHAIN_NAMES": PatternOptions(include_path="chainparamsbase.h"),
    "ipc::(DEFAULT_)?MAX_CONNECTIONS": PatternOptions(include_path="ipc/types.h"),
    "MAX_CLUSTER_COUNT_LIMIT": PatternOptions(include_path="txgraph.h"),
    "MAX_PREVOUTFETCH_THREADS": PatternOptions(include_path="node/settings.h"),
    "MAX_SCRIPTCHECK_THREADS": PatternOptions(include_path="node/settings.h"),
    "UNIX_EPOCH_TIME": PatternOptions(include_path="rpc/util.h", runtime=True),

    # Chain parameters
    "defaultChainParams": PatternOptions(extern=True),
    "testnetChainParams": PatternOptions(extern=True),
    "testnet4ChainParams": PatternOptions(extern=True),
    "signetChainParams": PatternOptions(extern=True),
    "regtestChainParams": PatternOptions(extern=True),
    "defaultBaseParams": PatternOptions(extern=True),
    "testnetBaseParams": PatternOptions(extern=True),
    "testnet4BaseParams": PatternOptions(extern=True),
    "signetBaseParams": PatternOptions(extern=True),
    "regtestBaseParams": PatternOptions(extern=True),

    # Misc expressions used as defaults and help arguments
    "args.": PatternOptions(extern=True),
    # Default values which are other settings, when the script is run after
    # the other setting was replaced already.
    "settings::": PatternOptions(extern=True),
    "BaseParams\\(\\)": PatternOptions(include_path="chainparamsbase.h", runtime=True),
    "DatabaseOptions": PatternOptions(include_path="wallet/db.h", runtime=True),
    "^def$": PatternOptions(extern=True),
    "embedded_asmap_doc": PatternOptions(extern=True),
    "!expected": PatternOptions(extern=True),
    "FormatAllOutputTypes\\(\\)": PatternOptions(include_path="outputtype.h", runtime=True),
    "FormatMoney\\(": PatternOptions(include_path="util/moneystr.h", runtime=True),
    "FormatOutputType\\(": PatternOptions(include_path="outputtype.h", runtime=True),
    "format_value": PatternOptions(extern=True),
    "gArgs": PatternOptions(extern=True),
    "GetDefaultDBCache\\(\\)": PatternOptions(include_path="node/caches.h", runtime=True),
    "Join\\(": PatternOptions(include_path="util/string.h", runtime=True),
    "lang_territory": PatternOptions(extern=True),
    "ListBlockFilterTypes\\(\\)": PatternOptions(include_path="blockfilter.h", runtime=True),
    "LogInstance\\(\\)": PatternOptions(include_path="logging.h", runtime=True),
    "mempool_limits.": PatternOptions(extern=True),
    "mempool_opts.": PatternOptions(extern=True),
    "nBytesPerSigOp": PatternOptions(include_path="policy/settings.h", runtime=True),
    "nDefaultDbBatchSize": PatternOptions(include_path="txdb.h"),
    "options\\.": PatternOptions(extern=True),
    "PathToString\\(": PatternOptions(include_path="util/fs.h", runtime=True),
    "pblock->nVersion": PatternOptions(extern=True),
    "proxy_doc": PatternOptions(extern=True),
    "uint8_t\\{": PatternOptions(ctype="uint8_t"),
    '"auto"': PatternOptions(extern=True),
    '"default"': PatternOptions(extern=True),
    '"regtest only; "': PatternOptions(runtime=True),
    '"xxx"': PatternOptions(extern=True),
    '"zzzzz"': PatternOptions(extern=True),
}

# Name mapping to give settings CamelCase names. Every word of every setting
# name needs an entry, see setting_type_name().
NAME_MAP = {
  "?": "Q",
  "a": "A",
  "acceptnonstdtxn": "AcceptNonstdTxn",
  "acceptstalefeeestimates": "AcceptStaleFeeEstimates",
  "addnode": "AddNode",
  "addresstype": "AddressType",
  "addrinfo": "AddrInfo",
  "alertnotify": "AlertNotify",
  "allowignoredconf": "AllowIgnoredConf",
  "asmap": "AsMap",
  "assumevalid": "AssumeValid",
  "asymptote": "Asymptote",
  "avoidpartialspends": "AvoidPartialSpends",
  "b": "B",
  "bantime": "BanTime",
  "bar": "Bar",
  "bind": "Bind",
  "blockfilterindex": "BlockFilterIndex",
  "blockmaxweight": "BlockMaxWeight",
  "blockmintxfee": "BlockMinTxFee",
  "blocknotify": "BlockNotify",
  "blockreconstructionextratxn": "BlockReconstructionExtraTxn",
  "blockreservedweight": "BlockReservedWeight",
  "blocksdir": "BlocksDir",
  "blocksonly": "BlocksOnly",
  "blocksxor": "BlocksXor",
  "blockversion": "BlockVersion",
  "booltest1": "BoolTest1",
  "booltest2": "BoolTest2",
  "booltest3": "BoolTest3",
  "booltest4": "BoolTest4",
  "bytespersigop": "BytesPerSigOp",
  "c": "C",
  "capturemessages": "CaptureMessages",
  "ccc": "Ccc",
  "chain": "Chain",
  "chainstate": "Chainstate",
  "changetype": "ChangeType",
  "check": "Check",
  "checkaddrman": "CheckAddrMan",
  "checkblockindex": "CheckBlockIndex",
  "checkblocks": "CheckBlocks",
  "checklevel": "CheckLevel",
  "checkmempool": "CheckMempool",
  "checkpoints": "CheckPoints",
  "choosedatadir": "ChooseDataDir",
  "cjdnsreachable": "CjdnsReachable",
  "coinstatsindex": "CoinStatsIndex",
  "color": "Color",
  "conf": "Conf",
  "connect": "Connect",
  "consolidatefeerate": "ConsolidateFeeRate",
  "create": "Create",
  "csv": "Csv",
  "d": "D",
  "daemon": "Daemon",
  "daemonwait": "DaemonWait",
  "datacarrier": "DataCarrier",
  "datacarriersize": "DataCarrierSize",
  "datadir": "DataDir",
  "dbbatchsize": "DbBatchSize",
  "dbcache": "DbCache",
  "dbcrashratio": "DbCrashRatio",
  "dblogsize": "DbLogSize",
  "debug": "Debug",
  "debugexclude": "DebugExclude",
  "debuglogfile": "DebugLogFile",
  "delin": "DelIn",
  "delout": "DelOut",
  "deprecatedrpc": "DeprecatedRpc",
  "dir": "Dir",
  "disablewallet": "DisableWallet",
  "discardfee": "DiscardFee",
  "discover": "Discover",
  "dns": "Dns",
  "dnsseed": "DnsSeed",
  "dumpfile": "DumpFile",
  "dustrelayfee": "DustRelayFee",
  "e": "E",
  "externalip": "ExternalIp",
  "f": "F",
  "fallbackfee": "FallbackFee",
  "fastprune": "FastPrune",
  "fff": "Fff",
  "filter": "Filter",
  "fixedseeds": "FixedSeeds",
  "flushwallet": "FlushWallet",
  "fo": "Fo",
  "foo": "Foo",
  "fooo": "FooO",
  "forcecompactdb": "ForceCompactDb",
  "forcednsseed": "ForceDnsSeed",
  "generate": "Generate",
  "getinfo": "GetInfo",
  "ggg": "Ggg",
  "h": "H",
  "help": "Help",
  "i": "I",
  "i2pacceptincoming": "I2pAcceptIncoming",
  "i2psam": "I2pSam",
  "iii": "Iii",
  "in": "In",
  "inboundrelaypercent": "InboundRelayPercent",
  "includeconf": "IncludeConf",
  "incrementalrelayfee": "IncrementalRelayFee",
  "inttest1": "IntTest1",
  "inttest2": "IntTest2",
  "inttest3": "IntTest3",
  "ipcbind": "IpcBind",
  "ipcchild": "IpcChild",
  "ipcconnect": "IpcConnect",
  "json": "Json",
  "keypool": "KeyPool",
  "lang": "Lang",
  "limitancestorcount": "LimitAncestorCount",
  "limitancestorsize": "LimitAncestorSize",
  "limitclustercount": "LimitClusterCount",
  "limitclustersize": "LimitClusterSize",
  "limitdescendantcount": "LimitDescendantCount",
  "limitdescendantsize": "LimitDescendantSize",
  "list": "List",
  "listen": "Listen",
  "listenonion": "ListenOnion",
  "load": "Load",
  "loadblock": "LoadBlock",
  "locktime": "LockTime",
  "logips": "LogIps",
  "loglevel": "LogLevel",
  "loglevelalways": "LogLevelAlways",
  "logratelimit": "LogRateLimit",
  "logsourcelocations": "LogSourceLocations",
  "logthreadnames": "LogThreadNames",
  "logtimemicros": "LogTimeMicros",
  "logtimestamps": "LogTimestamps",
  "maxapsfee": "MaxApsFee",
  "maxconnections": "MaxConnections",
  "maxfeerate": "MaxFeeRate",
  "maxmempool": "MaxMemPool",
  "maxorphantx": "MaxOrphanTx",
  "maxreceivebuffer": "MaxReceiveBuffer",
  "maxsendbuffer": "MaxSendBuffer",
  "maxsigcachesize": "MaxSigCacheSize",
  "maxtipage": "MaxTipAge",
  "maxtxfee": "MaxTxFee",
  "maxuploadtarget": "MaxUploadTarget",
  "mempoolexpiry": "MempoolExpiry",
  "min": "Min",
  "minimumchainwork": "MinimumChainWork",
  "minrelaytxfee": "MinRelayTxFee",
  "mintxfee": "MinTxFee",
  "mocktime": "MockTime",
  "named": "Named",
  "natpmp": "NatPmp",
  "netinfo": "NetInfo",
  "networkactive": "NetworkActive",
  "nob": "Nob",
  "nofff": "Nofff",
  "noggg": "Noggg",
  "noh": "Noh",
  "noi": "Noi",
  "nversion": "NVersion",
  "onion": "Onion",
  "onlynet": "OnlyNet",
  "opt1": "Opt1",
  "opt2": "Opt2",
  "opt3": "Opt3",
  "outaddr": "OutAddr",
  "outdata": "OutData",
  "outmultisig": "OutMultiSig",
  "outpubkey": "OutPubKey",
  "output": "Output",
  "outscript": "OutScript",
  "par": "Par",
  "paytxfee": "PayTxFee",
  "peerblockfilters": "PeerBlockFilters",
  "peerbloomfilters": "PeerBloomFilters",
  "peertimeout": "PeerTimeout",
  "permitbaremultisig": "PermitBareMultiSig",
  "persistmempool": "PersistMempool",
  "persistmempoolv1": "PersistMempoolV1",
  "pid": "Pid",
  "port": "Port",
  "prevoutfetchthreads": "PrevoutFetchThreads",
  "printpriority": "PrintPriority",
  "printtoconsole": "PrintToConsole",
  "pritest1": "PriTest1",
  "pritest2": "PriTest2",
  "pritest3": "PriTest3",
  "pritest4": "PriTest4",
  "privatebroadcast": "PrivateBroadcast",
  "privdb": "PrivDb",
  "proxy": "Proxy",
  "proxyrandomize": "ProxyRandomize",
  "prune": "Prune",
  "regtest": "RegTest",
  "reindex": "ReIndex",
  "reindex-chainstate": "ReIndexChainState",
  "replaceable": "Replaceable",
  "resetguisettings": "ResetGuiSettings",
  "rest": "Rest",
  "rpcallowip": "RpcAllowIp",
  "rpcauth": "RpcAuth",
  "rpcbind": "RpcBind",
  "rpcclienttimeout": "RpcClientTimeout",
  "rpcconnect": "RpcConnect",
  "rpccookiefile": "RpcCookieFile",
  "rpccookieperms": "RpcCookiePerms",
  "rpcdoccheck": "RpcDocCheck",
  "rpcid": "RpcId",
  "rpcmaxconnections": "RpcMaxConnections",
  "rpcpassword": "RpcPassword",
  "rpcport": "RpcPort",
  "rpcservertimeout": "RpcServerTimeout",
  "rpcthreads": "RpcThreads",
  "rpcuser": "RpcUser",
  "rpcwait": "RpcWait",
  "rpcwaittimeout": "RpcWaitTimeout",
  "rpcwallet": "RpcWallet",
  "rpcwhitelist": "RpcWhitelist",
  "rpcwhitelistdefault": "RpcWhitelistDefault",
  "rpcworkqueue": "RpcWorkQueue",
  "sanity": "Sanity",
  "seednode": "SeedNode",
  "server": "Server",
  "set": "Set",
  "settings": "Settings",
  "shrinkdebugfile": "ShrinkDebugFile",
  "shutdownnotify": "ShutdownNotify",
  "sign": "Sign",
  "signer": "Signer",
  "signet": "Signet",
  "signetchallenge": "SignetChallenge",
  "signetseednode": "SignetSeedNode",
  "spendzeroconfchange": "SpendZeroConfChange",
  "splash": "Splash",
  "startupnotify": "StartupNotify",
  "stdin": "Stdin",
  "stdinrpcpass": "StdinRpcPass",
  "stdinwalletpassphrase": "StdinWalletPassphrase",
  "stopafterblockimport": "StopAfterBlockImport",
  "stopatheight": "StopAtHeight",
  "strtest1": "StrTest1",
  "strtest2": "StrTest2",
  "swapbdbendian": "SwapBdbEndian",
  "test": "Test",
  "testactivationheight": "TestActivationHeight",
  "testdatadir": "TestDataDir",
  "testnet": "TestNet",
  "testnet4": "TestNet4",
  "time": "Time",
  "timeout": "Timeout",
  "torcontrol": "TorControl",
  "torpassword": "TorPassword",
  "txconfirmtarget": "TxConfirmTarget",
  "txid": "TxId",
  "txindex": "TxIndex",
  "txospenderindex": "TxoSpenderIndex",
  "txreconciliation": "TxReconciliation",
  "txsendrate": "TxSendRate",
  "uacomment": "UaComment",
  "uiplatform": "UiPlatform",
  "unsafesqlitesync": "UnsafeSqliteSync",
  "v2transport": "V2Transport",
  "value": "Value",
  "vbparams": "VbParams",
  "version": "Version",
  "wallet": "Wallet",
  "walletbroadcast": "WalletBroadcast",
  "walletcrosschain": "WalletCrossChain",
  "walletdir": "WalletDir",
  "walletnotify": "WalletNotify",
  "walletrbf": "WalletRbf",
  "walletrejectlongchains": "WalletRejectLongChains",
  "whitebind": "WhiteBind",
  "whitelist": "WhiteList",
  "whitelistforcerelay": "WhiteListForceRelay",
  "whitelistrelay": "WhiteListRelay",
  "withinternalbdb": "WithInternalBdb",
  "zmqpubhashblock": "ZmqPubHashBlock",
  "zmqpubhashblockhwm": "ZmqPubHashBlockHwm",
  "zmqpubhashtx": "ZmqPubHashTx",
  "zmqpubhashtxhwm": "ZmqPubHashTxHwm",
  "zmqpubrawblock": "ZmqPubRawBlock",
  "zmqpubrawblockhwm": "ZmqPubRawBlockHwm",
  "zmqpubrawtx": "ZmqPubRawTx",
  "zmqpubrawtxhwm": "ZmqPubRawTxHwm",
  "zmqpubsequence": "ZmqPubSequence",
  "zmqpubsequencehwm": "ZmqPubSequenceHwm",
  "zzz": "Zzz",
}

if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument('--setting', action='append', metavar='NAME',
                        help="Only replace calls for the setting with this name, like -proxy. Can be specified multiple times. By default all settings are replaced.")
    parser.add_argument('--tests-only', action='store_true',
                        help="Only replace calls for settings that are only used in test code.")
    parser.add_argument('--commit-each', action='store_true',
                        help="Make a separate scripted-diff commit for each setting, and one commit for all settings only used in test code, instead of leaving changes uncommitted.")
    args = parser.parse_args()
    src_dir = "src/"
    settings = collect_argument_information(src_dir)
    modify_source_files(settings, only=args.setting, tests_only=args.tests_only, commit_each=args.commit_each)
