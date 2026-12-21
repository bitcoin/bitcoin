// Copyright (c) 2021-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <core_io.h>
#include <script/script.h>
#include <util/strencodings.h>
#include <test/util/common.h>

#include <boost/test/unit_test.hpp>

BOOST_AUTO_TEST_SUITE(script_parse_tests)
BOOST_AUTO_TEST_CASE(parse_script)
{
    const std::vector<std::pair<std::string,std::string>> IN_OUT{
        // {IN: script string , OUT: hex string }
        {"", ""},
        {"0", "00"},
        {"1", "51"},
        {"2", "52"},
        {"3", "53"},
        {"4", "54"},
        {"5", "55"},
        {"6", "56"},
        {"7", "57"},
        {"8", "58"},
        {"9", "59"},
        {"10", "5a"},
        {"11", "5b"},
        {"12", "5c"},
        {"13", "5d"},
        {"14", "5e"},
        {"15", "5f"},
        {"16", "60"},
        {"17", "0111"},
        {"-9", "0189"},
        {"0x17", "17"},
        {"'17'", "023137"},
        {"ELSE", "67"},
        {"NOP10", "b9"},
    };
    std::string all_in;
    std::string all_out;
    for (const auto& [in, out] : IN_OUT) {
        BOOST_CHECK_EQUAL(HexStr(ParseScript(in)), out);
        all_in += " " + in + " ";
        all_out += out;
    }
    BOOST_CHECK_EQUAL(HexStr(ParseScript(all_in)), all_out);

    BOOST_CHECK_EXCEPTION(ParseScript("11111111111111111111"), std::runtime_error, HasReason("script parse error: decimal numeric value only allowed in the range -0xFFFFFFFF...0xFFFFFFFF"));
    BOOST_CHECK_EXCEPTION(ParseScript("11111111111"), std::runtime_error, HasReason("script parse error: decimal numeric value only allowed in the range -0xFFFFFFFF...0xFFFFFFFF"));
    BOOST_CHECK_EXCEPTION(ParseScript("OP_CHECKSIGADD"), std::runtime_error, HasReason("script parse error: unknown opcode"));
}
BOOST_AUTO_TEST_CASE(script_to_asm_str_short_push)
{
    // ScriptToAsmStr renders pushes of up to 4 bytes as decimal
    // numbers (their CScriptNum value) and longer pushes as hex.
    // Pin that rendering so any future format change is deliberate.
    // See #7996.
    BOOST_CHECK_EQUAL(ScriptToAsmStr(CScript{}), "");
    // OP_n goes through the opcode-name branch, not the push branch.
    BOOST_CHECK_EQUAL(ScriptToAsmStr(CScript() << OP_1), "1");
    // Empty push (OP_0): CScriptNum of an empty vector is 0.
    BOOST_CHECK_EQUAL(ScriptToAsmStr(CScript() << std::vector<unsigned char>{}), "0");
    // 1-byte push: 0x2a == 42.
    BOOST_CHECK_EQUAL(ScriptToAsmStr(CScript() << std::vector<unsigned char>{0x2a}), "42");
    // 4-byte push: little-endian 01 02 03 04 == 0x04030201 == 67305985.
    // This is the ambiguity from #7996: indistinguishable in asm
    // output from a numeric push of 67305985.
    BOOST_CHECK_EQUAL(ScriptToAsmStr(CScript() << std::vector<unsigned char>{0x01, 0x02, 0x03, 0x04}), "67305985");
    // 5-byte push crosses into the hex branch.
    BOOST_CHECK_EQUAL(ScriptToAsmStr(CScript() << std::vector<unsigned char>{0x01, 0x02, 0x03, 0x04, 0x05}), "0102030405");
    // Negative short push: 0x81 is sign-magnitude -1.
    BOOST_CHECK_EQUAL(ScriptToAsmStr(CScript() << std::vector<unsigned char>{0x81}), "-1");
    // Mixed script: push followed by an opcode, space-separated.
    BOOST_CHECK_EQUAL(ScriptToAsmStr(CScript() << std::vector<unsigned char>{0x2a} << OP_CHECKSIG), "42 OP_CHECKSIG");
}
BOOST_AUTO_TEST_SUITE_END()
