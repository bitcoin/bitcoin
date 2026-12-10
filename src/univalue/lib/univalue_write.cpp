// Copyright 2014 BitPay Inc.
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/licenses/mit-license.php.

#include <univalue.h>
#include <univalue_escapes.h>

#include <string>
#include <vector>

static void WriteQuoted(std::string& out, const std::string& value)
{
    out.push_back('"');
    size_t start{0};
    for (size_t i{0}; i < value.size(); ++i) {
        if (const char* escape = escapes[static_cast<unsigned char>(value[i])]) {
            out.append(value, start, i - start);
            out.append(escape);
            start = i + 1;
        }
    }
    out.append(value, start, std::string::npos);
    out.push_back('"');
}

std::string UniValue::write(unsigned int prettyIndent,
                            unsigned int indentLevel) const
{
    std::string s;
    s.reserve(1024);

    writeTo(s, prettyIndent, indentLevel);
    return s;
}

// NOLINTNEXTLINE(misc-no-recursion)
void UniValue::writeTo(std::string& s, unsigned int prettyIndent, unsigned int indentLevel) const
{
    unsigned int modIndent = indentLevel;
    if (modIndent == 0)
        modIndent = 1;

    switch (typ) {
    case VNULL:
        s += "null";
        break;
    case VOBJ:
        writeObject(prettyIndent, modIndent, s);
        break;
    case VARR:
        writeArray(prettyIndent, modIndent, s);
        break;
    case VSTR:
        WriteQuoted(s, val);
        break;
    case VNUM:
        s += val;
        break;
    case VBOOL:
        s += (val == "1" ? "true" : "false");
        break;
    }
}

static void indentStr(unsigned int prettyIndent, unsigned int indentLevel, std::string& s)
{
    s.append(prettyIndent * indentLevel, ' ');
}

// NOLINTNEXTLINE(misc-no-recursion)
void UniValue::writeArray(unsigned int prettyIndent, unsigned int indentLevel, std::string& s) const
{
    s += '[';
    if (prettyIndent)
        s += '\n';

    for (unsigned int i = 0; i < values.size(); i++) {
        if (prettyIndent)
            indentStr(prettyIndent, indentLevel, s);
        values[i].writeTo(s, prettyIndent, indentLevel + 1);
        if (i != (values.size() - 1)) {
            s += ',';
        }
        if (prettyIndent)
            s += '\n';
    }

    if (prettyIndent)
        indentStr(prettyIndent, indentLevel - 1, s);
    s += ']';
}

// NOLINTNEXTLINE(misc-no-recursion)
void UniValue::writeObject(unsigned int prettyIndent, unsigned int indentLevel, std::string& s) const
{
    s += '{';
    if (prettyIndent)
        s += '\n';

    for (unsigned int i = 0; i < keys.size(); i++) {
        if (prettyIndent)
            indentStr(prettyIndent, indentLevel, s);
        WriteQuoted(s, keys[i]);
        s.push_back(':');
        if (prettyIndent)
            s += ' ';
        values.at(i).writeTo(s, prettyIndent, indentLevel + 1);
        if (i != (values.size() - 1))
            s += ',';
        if (prettyIndent)
            s += '\n';
    }

    if (prettyIndent)
        indentStr(prettyIndent, indentLevel - 1, s);
    s += '}';
}

